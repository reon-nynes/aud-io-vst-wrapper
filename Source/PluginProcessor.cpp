#include "PluginProcessor.h"
#include <string>
#include <string_view>
#include <utility>

static constexpr std::string_view allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
static constexpr size_t maxNameLength = 64;
static constexpr std::string_view sourcePrefix = "AudIO_";
static constexpr auto defaultSourceName = "AudIO_Source";

// The choice indices are also stored in AIW2 project state.
enum Mode { disable = 0, muteOnPlayback = 1, muteAll = 2 };

static bool validName(std::string_view name)
{
    return !name.empty() && name.size() <= maxNameLength && name.front() != '-' && name.front() != '_'
        && name.find_first_not_of(allowed) == std::string_view::npos;
}

static juce::String trackSourceName(const juce::String& track)
{
    std::string name;
    bool separator = false;
    for (char c : track.toStdString())
    {
        if (allowed.find(c) == std::string_view::npos || (name.empty() && (c == '-' || c == '_')))
        {
            separator = !name.empty();
            continue;
        }
        const auto prefixLength = name.starts_with(sourcePrefix) ? 0 : sourcePrefix.size();
        if (prefixLength + name.size() + (separator ? 2 : 1) > maxNameLength)
            break;
        if (separator)
            name += '_';
        name += c;
        separator = false;
    }
    if (name.empty())
        return defaultSourceName;
    if (!name.starts_with(sourcePrefix))
        name.insert(0, sourcePrefix);
    return juce::String(name);
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      mode(new juce::AudioParameterChoice({ "mode", 1 }, "Mode",
          { "Disable", "Passthrough (Mute on Playback)", "Passthrough (Mute All)" }, muteOnPlayback)),
      assignedName(defaultSourceName)
{
    addParameter(mode);
}

bool PluginProcessor::isBusesLayoutSupported(const BusesLayout& layout) const
{
    const auto input = layout.getMainInputChannelSet();
    return input == layout.getMainOutputChannelSet()
        && (input == juce::AudioChannelSet::mono() || input == juce::AudioChannelSet::stereo());
}

juce::String PluginProcessor::sourceName() const
{
    const std::lock_guard lock(control);
    return assignedName;
}

juce::String PluginProcessor::sendError() const
{
    const std::lock_guard lock(control);
    if (format.channels != 0 && !sender)
        return "Cannot start AudIO. Press Apply to retry.";
    if (trackRenameFailed)
        return "Could not follow the track name. Previous source retained.";
    return writeFailed.load() ? "AudIO could not send audio." : juce::String();
}

juce::Result PluginProcessor::applyName(const juce::String& name, const juce::String& expected)
{
    if (!validName(name.toRawUTF8()))
        return juce::Result::fail("Use 1-64 letters, digits, - or _. Start with a letter or digit.");

    const std::lock_guard lock(control);
    if (expected.isNotEmpty() && expected != assignedName)
        return juce::Result::fail("Source changed. Check the name and press Apply again.");
    const auto result = setSourceNameLocked(name);
    if (result.wasOk() || !sender)
        explicitName = true;
    trackRenameFailed = false;
    return result;
}

void PluginProcessor::updateTrackProperties(const TrackProperties& properties)
{
    if (!properties.name)
        return;

    {
        const std::lock_guard lock(control);
        if (properties.name == lastTrackName && !trackRenameFailed)
            return;

        // Hosts may restore a saved source before delivering the first track name.
        const auto previousTrack = std::exchange(lastTrackName, properties.name);
        if (!previousTrack && explicitName)
            return;

        // Keep an assigned duplicate suffix when two track names sanitize identically.
        const auto name = trackSourceName(*properties.name);
        if (previousTrack && !explicitName && !trackRenameFailed && name == trackSourceName(*previousTrack))
            return;

        explicitName = false;
        const auto previous = assignedName;
        trackRenameFailed = setSourceNameLocked(name).failed() && sender != nullptr;
        if (previous == assignedName)
            return;
    }
    updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
}

juce::Result PluginProcessor::setSourceNameLocked(const juce::String& name)
{
    if (!sender)
        assignedName = name;
    if (format.channels != 0 && (!sender || name != assignedName))
        return openSender(name);
    return juce::Result::ok();
}

juce::Result PluginProcessor::openSender(const juce::String& name)
{
    aud_io_sender* handle = nullptr;
    if (aud_io_sender_open(name.toRawUTF8(), &format, &handle) != AUD_IO_OK)
        return juce::Result::fail("Could not open this AudIO source.");

    Sender replacement(handle, aud_io_sender_close);
    aud_io_source info {};
    if (aud_io_sender_info(handle, &info) != AUD_IO_OK)
        return juce::Result::fail("Could not read the assigned AudIO name.");

    assignedName = info.name;
    {
        // JUCE holds this lock during processBlock. Only swap handles here, never open or close.
        const juce::ScopedLock lock(getCallbackLock());
        sender.swap(replacement);
        writeFailed.store(false);
    }
    return juce::Result::ok();
}

void PluginProcessor::prepareToPlay(double sampleRate, int)
{
    const std::lock_guard lock(control);
    format = { (uint32_t) juce::roundToInt(sampleRate), (uint32_t) getTotalNumInputChannels(), AUD_IO_F32, 0 };
    if (sender && aud_io_sender_set_format(sender.get(), &format) != AUD_IO_OK)
        sender.reset();
    if (!sender)
        openSender(assignedName);
}

void PluginProcessor::releaseResources()
{
    const std::lock_guard lock(control);
    sender.reset();
    format = {};
    writeFailed.store(false);
}

static bool transportPlaying(juce::AudioPlayHead* playHead)
{
    if (playHead != nullptr)
        if (const auto position = playHead->getPosition())
            return position->getIsPlaying();

    // Allow live audio in hosts that provide no transport information.
    return true;
}

void PluginProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&)
{
    const int currentMode = mode->getIndex();
    if (currentMode == disable)
        return;

    // Hosts can report a rolling transport during an offline bounce.
    const bool playback = !isNonRealtime() && transportPlaying(getPlayHead());
    const int channels = audio.getNumChannels();
    if (playback && sender && (channels == 1 || channels == 2))
    {
        for (int offset = 0; offset < audio.getNumSamples(); offset += maxFrames)
        {
            const int frames = std::min(maxFrames, audio.getNumSamples() - offset);
            const float* pcm = audio.getReadPointer(0, offset);
            if (channels == 2)
            {
                const float* right = audio.getReadPointer(1, offset);
                for (int i = 0; i < frames; ++i)
                {
                    interleaved[2 * i] = pcm[i];
                    interleaved[2 * i + 1] = right[i];
                }
                pcm = interleaved.data();
            }
            const auto written = aud_io_sender_write(sender.get(), pcm, frames * channels * sizeof(float), frames);
            writeFailed.store(written != (uint32_t) frames, std::memory_order_relaxed);
        }
    }
    if (playback || currentMode == muteAll)
        audio.clear();
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& data)
{
    const auto name = sourceName();
    juce::MemoryOutputStream out(data, false);
    out.write("AIW2", 4);
    out.writeByte(static_cast<char>(name.length()));
    out.writeByte(static_cast<char>(mode->getIndex()));
    out.write(name.toRawUTF8(), name.getNumBytesAsUTF8());
}

void PluginProcessor::setStateInformation(const void* data, int size)
{
    if (data == nullptr || size < 7 || size > 70)
        return;

    const std::string_view state(static_cast<const char*>(data), size);
    const auto name = state.substr(6);
    if (state[4] != size - 6 || !validName(name))
        return;

    const auto value = static_cast<unsigned char>(state[5]);
    if (state.starts_with("AIW2") && value <= muteAll)
        *mode = value;
    else if (state.starts_with("AIW1") && value <= 1)
        *mode = value ? disable : muteAll; // Preserve the old DAW output.
    else
        return;

    applyName(juce::String(name.data(), name.size()));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
