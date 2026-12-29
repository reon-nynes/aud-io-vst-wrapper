#include "PluginProcessor.h"

namespace
{
class Editor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit Editor(PluginProcessor& p)
        : AudioProcessorEditor(p), owner(p)
    {
        field.setComponentID("source");
        field.setTitle("Source name");
        field.setJustification(juce::Justification::centredLeft);
        field.setIndents(10, 0);
        field.setFont(juce::FontOptions(17.0f));
        field.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff10151b));
        field.setColour(juce::TextEditor::outlineColourId, juce::Colour(0xff46515b));
        field.setColour(juce::TextEditor::focusedOutlineColourId, accent);
        field.setColour(juce::TextEditor::textColourId, text);
        field.onEscapeKey = [this] { resetField(); };
        field.onTextChange = [this] { editError.clear(); refresh(); };
        addAndMakeVisible(field);

        apply.setComponentID("apply");
        apply.setColour(juce::TextButton::buttonColourId, accent);
        apply.setColour(juce::TextButton::textColourOffId, juce::Colour(0xff071c1b));
        apply.onClick = [this]
        {
            auto result = owner.applyName(field.getText(), lastName);
            if (result.failed())
            {
                editError = result.getErrorMessage();
                syncName();
                return;
            }
            const bool changed = owner.sourceName() != lastName;
            resetField();
            if (changed)
                owner.updateHostDisplay(juce::AudioProcessorListener::ChangeDetails()
                                            .withNonParameterStateChanged(true));
        };
        addAndMakeVisible(apply);

        mode.setComponentID("mode");
        mode.setTitle("Mode");
        mode.setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff10151b));
        mode.setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff46515b));
        mode.setColour(juce::ComboBox::focusedOutlineColourId, accent);
        mode.setColour(juce::ComboBox::arrowColourId, accent);
        mode.setColour(juce::ComboBox::textColourId, text);
        mode.addItemList(p.mode->choices, 1);
        attachment.emplace(*p.mode, mode);
        addAndMakeVisible(mode);
        feedback.setFont(juce::FontOptions(14.0f));
        feedback.setBorderSize({});
        addAndMakeVisible(feedback);

        setSize(424, 228);
        resetField();
        startTimerHz(4);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff1b222a));
        g.setColour(accent);
        float x = 22;
        for (float h : { 6.f, 15.f, 24.f, 12.f, 7.f })
        {
            g.fillRoundedRectangle(x, 29 - h / 2, 3, h, 1.5f);
            x += 5;
        }
        g.setColour(text);
        g.setFont(juce::FontOptions(21.0f, juce::Font::bold));
        g.drawText("AudIO Wrapper", 55, 12, 320, 34, juce::Justification::centredLeft);
        g.setColour(juce::Colour(0xff37414b));
        g.fillRect(0, 56, getWidth(), 1);
        g.setColour(juce::Colour(0xffc3ced8));
        g.setFont(juce::FontOptions(15.0f));
        g.drawText("Source name", 22, 67, 240, 22, juce::Justification::centredLeft);
        g.drawText("Mode", 22, 154, 240, 22, juce::Justification::centredLeft);
    }

    void resized() override
    {
        field.setBounds(22, 94, 286, 35);
        apply.setBounds(318, 94, 84, 35);
        feedback.setBounds(22, 131, 380, 22);
        mode.setBounds(22, 181, 380, 35);
    }

private:
    void resetField()
    {
        lastName = owner.sourceName();
        field.setText(lastName, false);
        editError.clear();
        refresh();
    }

    void timerCallback() override { syncName(); }

    void syncName()
    {
        const auto current = owner.sourceName();
        if (current != lastName)
        {
            if (field.getText() == lastName)
            {
                field.setText(current, false);
                editError.clear();
            }
            lastName = current;
        }
        refresh();
    }

    void refresh()
    {
        auto message = editError.isNotEmpty() ? editError : owner.sendError();
        const bool failed = message.isNotEmpty();
        if (!failed && field.getText() != lastName)
            message = "Current name: " + lastName;
        feedback.setColour(juce::Label::textColourId, juce::Colour(failed ? 0xffffb38e : 0xffa8b8c7));
        feedback.setText(message, juce::dontSendNotification);
    }

    const juce::Colour accent { 0xff69dfc7 }, text { 0xfff1f6fa };
    PluginProcessor& owner;
    juce::TextEditor field;
    juce::TextButton apply { "Apply" };
    juce::ComboBox mode;
    juce::Label feedback;
    std::optional<juce::ComboBoxParameterAttachment> attachment;
    juce::String lastName, editError;
};
}

juce::AudioProcessorEditor* PluginProcessor::createEditor()
{
    return new Editor(*this);
}
