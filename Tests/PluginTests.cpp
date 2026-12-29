#include "PluginProcessor.h"
#include <aud_io.hpp>
#include <iostream>
#include <stdexcept>
#define NOMINMAX
#include <windows.h>

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)

enum ModeIndex { disabled, muteOnPlayback, muteAll };

static void testNamesAndState(const juce::String& name)
{
    PluginProcessor first, second;
    CHECK(first.sourceName() == "AudIO_Source");
    CHECK(first.mode->getIndex() == muteOnPlayback);
    CHECK(first.applyName(name).wasOk());
    CHECK(second.applyName(name).wasOk());
    first.prepareToPlay(48000, 256);
    second.prepareToPlay(48000, 256);
    CHECK(first.sourceName() == name);
    CHECK(second.sourceName() == name + "_1");
    const auto source = aud_io::get_source(name.toStdString());
    CHECK(source.has_value());
    for (auto invalid : { "", "space here", "-leading", "_leading", "a/b", "a.b" })
        CHECK(first.applyName(invalid).failed());
    const auto longest = juce::String::repeatedString("A", 64);
    CHECK(first.applyName(longest + "B").failed());
    CHECK(first.applyName(name).wasOk());
    CHECK(aud_io::get_source(name.toStdString()).value().generation == source->generation);

    *second.mode = muteAll;
    juce::MemoryBlock saved;
    second.getStateInformation(saved);
    second.releaseResources();
    CHECK(!aud_io::get_source((name + "_1").toStdString()));
    PluginProcessor unavailable;
    unavailable.prepareToPlay(0, 256);
    CHECK(unavailable.sendError().isNotEmpty());
    unavailable.setStateInformation(saved.getData(), (int) saved.getSize());
    CHECK(unavailable.mode->getIndex() == muteAll);
    CHECK(unavailable.sourceName() == name + "_1");
    unavailable.prepareToPlay(48000, 256);
    CHECK(unavailable.sendError().isEmpty());
    CHECK(aud_io::get_source((name + "_1").toStdString()));
    unavailable.releaseResources();
    CHECK(first.applyName(longest).wasOk());
    CHECK(!aud_io::get_source(name.toStdString()));
    const auto original = aud_io::get_source(first.sourceName().toStdString()).value();
    first.setStateInformation(saved.getData(), (int) saved.getSize() - 1);
    CHECK(first.sourceName() == original.name && first.mode->getIndex() == muteOnPlayback);
    // Corrupt the version, name length, mode and first name byte.
    for (int index : { 3, 4, 5, 6 })
    {
        auto corrupt = saved;
        corrupt[index] = 0xff;
        first.setStateInformation(corrupt.getData(), (int) corrupt.getSize());
        CHECK(first.sourceName() == original.name && first.mode->getIndex() == muteOnPlayback);
        CHECK(aud_io::get_source(original.name).value().generation == original.generation);
    }
    first.setStateInformation(saved.getData(), (int) saved.getSize());
    first.setStateInformation("bad", 3);
    CHECK(first.mode->getIndex() == muteAll);
    CHECK(first.sourceName() == name + "_1");
    CHECK(aud_io::get_source((name + "_1").toStdString()));
}

static void testModeState()
{
    PluginProcessor processor;
    CHECK(processor.applyName("Saved").wasOk());
    for (auto mode : { disabled, muteOnPlayback, muteAll })
    {
        *processor.mode = mode;
        juce::MemoryBlock saved;
        processor.getStateInformation(saved);
        CHECK(saved.getSize() == 11 && saved[3] == '2' && saved[5] == mode);
        *processor.mode = (mode + 1) % 3;
        processor.setStateInformation(saved.getData(), (int) saved.getSize());
        CHECK(processor.mode->getIndex() == mode);
    }

    // AIW1 saved a boolean. Preserve the old DAW output on project load.
    char legacy[] = { 'A', 'I', 'W', '1', 3, 1, 'O', 'l', 'd' };
    processor.setStateInformation(legacy, sizeof legacy);
    CHECK(processor.sourceName() == "Old" && processor.mode->getIndex() == disabled);
    legacy[5] = 0;
    processor.setStateInformation(legacy, sizeof legacy);
    CHECK(processor.mode->getIndex() == muteAll);
    legacy[6] = 'X';
    legacy[5] = 2;
    processor.setStateInformation(legacy, sizeof legacy);
    CHECK(processor.sourceName() == "Old" && processor.mode->getIndex() == muteAll);
    legacy[3] = '2';
    legacy[5] = 3;
    processor.setStateInformation(legacy, sizeof legacy);
    CHECK(processor.sourceName() == "Old" && processor.mode->getIndex() == muteAll);
}

static void testTrackNames(const juce::String& name)
{
    PluginProcessor processor;
    processor.updateTrackProperties({ .colourARGB = 0xffabcdef });
    CHECK(processor.sourceName() == "AudIO_Source");
    processor.updateTrackProperties({ .name = "  --Lead /  Vocals-2! " });
    CHECK(processor.sourceName() == "AudIO_Lead_Vocals-2");
    processor.updateTrackProperties({ .name = "01_Kick--In" });
    CHECK(processor.sourceName() == "AudIO_01_Kick--In");
    processor.updateTrackProperties({ .name = "AudIO_Main Bus" });
    CHECK(processor.sourceName() == "AudIO_Main_Bus");
    const auto longest = "AudIO_" + juce::String::repeatedString("z", 58);
    processor.updateTrackProperties({ .name = juce::String::repeatedString("z", 90) });
    CHECK(processor.sourceName() == longest);
    processor.updateTrackProperties({ .name = longest + "more" });
    CHECK(processor.sourceName() == longest);
    const auto almostFull = juce::String::repeatedString("a", 57);
    processor.updateTrackProperties({ .name = almostFull + " / more" });
    CHECK(processor.sourceName() == "AudIO_" + almostFull);
    processor.updateTrackProperties({ .name = juce::String::charToString(0x97f3) + " --" });
    CHECK(processor.sourceName() == "AudIO_Source");

    const auto track = name + " Bass";
    const auto source = "AudIO_" + name + "_Bass";
    processor.prepareToPlay(0, 256);
    processor.updateTrackProperties({ .name = track });
    CHECK(processor.sendError().isNotEmpty());
    processor.prepareToPlay(48000, 256);
    CHECK(processor.sendError().isEmpty());
    CHECK(aud_io::get_source(source.toStdString()));
    PluginProcessor duplicate;
    duplicate.prepareToPlay(48000, 256);
    duplicate.updateTrackProperties({ .name = track });
    CHECK(duplicate.sourceName() == source + "_1");
    duplicate.updateTrackProperties({ .name = track, .colourARGB = 0xff112233 });
    duplicate.updateTrackProperties({ .name = name + "/Bass" });
    CHECK(duplicate.sourceName() == source + "_1");

    CHECK(processor.applyName(name).wasOk());
    processor.updateTrackProperties({});
    processor.updateTrackProperties({ .name = track, .colourARGB = 0xff112233 });
    CHECK(processor.sourceName() == name);
    juce::MemoryBlock saved;
    processor.getStateInformation(saved);
    processor.updateTrackProperties({ .name = name + "/Bass" });
    CHECK(processor.sourceName() == source);
    CHECK(!aud_io::get_source(name.toStdString()));
    processor.updateTrackProperties({ .name = name + " Keys" });
    CHECK(!aud_io::get_source(source.toStdString()));
    CHECK(aud_io::get_source(("AudIO_" + name + "_Keys").toStdString()));

    PluginProcessor restored;
    restored.setStateInformation(saved.getData(), (int) saved.getSize());
    restored.updateTrackProperties({ .name = track });
    CHECK(restored.sourceName() == name);
    restored.updateTrackProperties({ .name = "Backing Vocals" });
    CHECK(restored.sourceName() == "AudIO_Backing_Vocals");
    restored.updateTrackProperties({ .name = "" });
    CHECK(restored.sourceName() == "AudIO_Source");
}

static float sample(int frame, int channel)
{
    return (channel == 0 ? 1.0f : -1.0f) * (1 + frame % 127) / 128.0f;
}

struct TestPlayHead final : juce::AudioPlayHead
{
    juce::Optional<PositionInfo> position;
    juce::Optional<PositionInfo> getPosition() const override { return position; }
};

static void testRouting(const juce::String& name, int channels)
{
    TestPlayHead playHead;
    PluginProcessor processor;
    processor.setPlayHead(&playHead);
    processor.setPlayConfigDetails(channels, channels, 48000, 256);
    CHECK(processor.applyName(name).wasOk());
    juce::MidiBuffer midi;
    for (int rate : { 48000, 44100 })
    {
        processor.prepareToPlay(rate, 256);
        CHECK(processor.sendError().isEmpty());
        auto receiver = aud_io::Receiver::open_native(name.toStdString());
        CHECK(receiver.source_format().sample_rate == rate);
        CHECK(receiver.source_format().channels == channels);
        CHECK(receiver.source_format().sample_type == AUD_IO_F32);
        for (auto mode : { disabled, muteOnPlayback, muteAll })
        {
            *processor.mode = mode;
            auto checkBlock = [&] (int size, bool send, bool mute)
            {
                juce::AudioBuffer<float> audio(channels, size);
                for (int c = 0; c < channels; ++c)
                    for (int i = 0; i < size; ++i)
                        audio.setSample(c, i, sample(i, c));
                processor.processBlock(audio, midi);
                for (int pos = 0; pos < size; pos += 8192)
                {
                    const int count = std::min(size - pos, 8192);
                    std::vector<float> pcm(count * channels);
                    CHECK(receiver.read_native(pcm.data(), pcm.size() * sizeof(float), count).frames == (send ? count : 0));
                    for (int i = 0; i < count; ++i)
                        for (int c = 0; c < channels; ++c)
                        {
                            if (send)
                                CHECK(pcm[i * channels + c] == sample(i + pos, c));
                            CHECK(audio.getSample(c, i + pos) == (mute ? 0.0f : sample(i + pos, c)));
                        }
                }
            };

            const bool enabled = mode != disabled;
            playHead.position.emplace().setIsPlaying(true);
            for (int size : { 0, 256, 8193 })
                checkBlock(size, enabled, enabled);
            // Offline rendering takes priority even when the host reports playback.
            processor.setNonRealtime(true);
            checkBlock(256, false, mode == muteAll);
            processor.setNonRealtime(false);
            playHead.position->setIsPlaying(false);
            checkBlock(256, false, mode == muteAll);
            playHead.position.reset();
            checkBlock(256, enabled, enabled);
        }
        juce::AudioBuffer<float> bypass(channels, 1);
        bypass.setSample(0, 0, 0.25f);
        processor.processBlockBypassed(bypass, midi);
        CHECK(bypass.getSample(0, 0) == 0.25f);
        float unused[2];
        CHECK(receiver.read_native(unused, sizeof unused, 1).frames == 0);
    }
    processor.releaseResources();
    processor.releaseResources();
    CHECK(!aud_io::get_source(name.toStdString()));
}

static void dispatchEvents()
{
    MSG message;
    while (PeekMessage(&message, nullptr, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&message);
        DispatchMessage(&message);
    }
}

static void testEditor(const juce::String& name)
{
    PluginProcessor processor;
    CHECK(processor.applyName(name).wasOk());
    processor.prepareToPlay(48000, 256);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    CHECK(editor != nullptr);
    auto* field = dynamic_cast<juce::TextEditor*>(editor->findChildWithID("source"));
    auto* apply = dynamic_cast<juce::TextButton*>(editor->findChildWithID("apply"));
    auto* mode = dynamic_cast<juce::ComboBox*>(editor->findChildWithID("mode"));
    CHECK(field && apply && mode);
    CHECK(mode->getNumItems() == 3 && mode->getSelectedItemIndex() == muteOnPlayback);
    CHECK(mode->getItemText(disabled).equalsIgnoreCase("Disable"));
    CHECK(mode->getItemText(muteOnPlayback).equalsIgnoreCase("Passthrough (Mute on Playback)"));
    CHECK(mode->getItemText(muteAll).equalsIgnoreCase("Passthrough (Mute All)"));
    *processor.mode = disabled;
    dispatchEvents();
    CHECK(mode->getSelectedItemIndex() == disabled);
    CHECK(field->getText() == name);
    field->setText("Draft");
    field->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
    field->focusLost(juce::Component::focusChangedByMouseClick);
    mode->setSelectedItemIndex(muteAll, juce::sendNotificationSync);
    dispatchEvents();
    CHECK(processor.sourceName() == name);
    CHECK(processor.mode->getIndex() == muteAll);
    field->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
    dispatchEvents();
    CHECK(field->getText() == name);
    field->setText("no spaces");
    apply->triggerClick();
    dispatchEvents();
    CHECK(processor.sourceName() == name);
    CHECK(aud_io::get_source(name.toStdString()));
    const auto next = name + "-new";
    field->setText(next);
    apply->triggerClick();
    dispatchEvents();
    CHECK(processor.sourceName() == next);
    CHECK(!aud_io::get_source(name.toStdString()));
    CHECK(processor.applyName(name).wasOk());
    const auto generation = aud_io::get_source(name.toStdString()).value().generation;
    apply->onClick();
    CHECK(processor.sourceName() == name);
    CHECK(field->getText() == name);
    CHECK(aud_io::get_source(name.toStdString()).value().generation == generation);
    field->setText(next);
    CHECK(processor.applyName(name + "-external").wasOk());
    apply->onClick();
    CHECK(processor.sourceName() == name + "-external" && field->getText() == next);
    apply->onClick();
    CHECK(processor.sourceName() == next);
    field->setText("Unapplied");
    editor.reset();
    CHECK(processor.sourceName() == next);
    auto receiver = aud_io::Receiver::open_native(next.toStdString());
    juce::AudioBuffer<float> audio(2, 1);
    audio.setSample(0, 0, 0.25f);
    audio.setSample(1, 0, -0.5f);
    juce::MidiBuffer midi;
    processor.processBlock(audio, midi);
    float received[2];
    CHECK(receiver.read_native(received, sizeof received, 1).frames == 1);
    CHECK(received[0] == 0.25f && received[1] == -0.5f);
    CHECK(audio.getSample(0, 0) == 0.0f && audio.getSample(1, 0) == 0.0f);
}

int main() try
{
    juce::ScopedJuceInitialiser_GUI init;
    const auto name = "AudIO-Test-" + juce::Uuid().toString();
    testTrackNames(name);
    testEditor(name);
    testNamesAndState(name);
    testModeState();
    testRouting(name, 1);
    testRouting(name, 2);
    std::cout << "All plug-in checks passed\n";
}
catch (const std::exception& error)
{
    std::cerr << "Failed: " << error.what() << '\n';
    return 1;
}
