#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <aud_io.h>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

class PluginProcessor final : public juce::AudioProcessor
{
public:
    PluginProcessor();
    juce::AudioParameterBool* const passthrough;
    juce::String sourceName() const;
    juce::String sendError() const;
    juce::Result applyName(const juce::String& name, const juce::String& expected = {});
    void updateTrackProperties(const TrackProperties&) override;

    void prepareToPlay(double sampleRate, int blockSize) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    using AudioProcessor::processBlock;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

private:
    juce::Result setSourceNameLocked(const juce::String& name);
    juce::Result openSender(const juce::String& name);

    mutable std::mutex control;
    juce::String assignedName { "AudIO" };
    std::optional<juce::String> lastTrackName;
    bool explicitName = false;
    bool trackRenameFailed = false;
    aud_io_format format {};
    using Sender = std::unique_ptr<aud_io_sender, decltype(&aud_io_sender_close)>;
    Sender sender { nullptr, aud_io_sender_close };
    std::atomic<bool> writeFailed { false };
    static constexpr int maxFrames = 8192;
    std::array<float, maxFrames * 2> interleaved;
};
