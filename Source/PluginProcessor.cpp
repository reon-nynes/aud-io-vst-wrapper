#include "PluginProcessor.h"
#include <string_view>

static bool validName(std::string_view name)
{
    return !name.empty() && name.size() <= 64 && name.front() != '-' && name.front() != '_'
        && name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")
               == std::string_view::npos;
}

PluginProcessor::PluginProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      passthrough(new juce::AudioParameterBool({ "passthrough", 1 }, "Passthrough", true))
{
    addParameter(passthrough);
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
    return writeFailed.load() ? "AudIO could not send audio." : juce::String();
}

juce::Result PluginProcessor::applyName(const juce::String& name, const juce::String& expected)
{
    if (!validName(name.toRawUTF8()))
        return juce::Result::fail("Use 1-64 letters, digits, - or _. Start with a letter or digit.");

    const std::lock_guard lock(control);
    if (expected.isNotEmpty() && expected != assignedName)
        return juce::Result::fail("Source changed. Check the name and press Apply again.");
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

void PluginProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer&)
{
    const int channels = audio.getNumChannels();
    if (sender && (channels == 1 || channels == 2))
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
    if (!passthrough->get())
        audio.clear();
}

void PluginProcessor::getStateInformation(juce::MemoryBlock& data)
{
    const auto name = sourceName();
    juce::MemoryOutputStream out(data, false);
    out.write("AIW1", 4);
    out.writeByte(static_cast<char>(name.length()));
    out.writeBool(passthrough->get());
    out.write(name.toRawUTF8(), name.getNumBytesAsUTF8());
}

void PluginProcessor::setStateInformation(const void* data, int size)
{
    if (data == nullptr || size < 7 || size > 70)
        return;

    const std::string_view state(static_cast<const char*>(data), size);
    const auto name = state.substr(6);
    if (!state.starts_with("AIW1") || state[4] != size - 6
        || (state[5] != 0 && state[5] != 1) || !validName(name))
        return;

    *passthrough = state[5] != 0;
    applyName(juce::String(name.data(), name.size()));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
