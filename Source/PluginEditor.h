#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"

//==============================================================================
/** Drop zone + loader for one recording. */
class FileSlotComponent final : public juce::Component,
                                public juce::FileDragAndDropTarget
{
public:
    FileSlotComponent (const juce::String& title, const juce::String& hint, juce::Colour accent);

    std::function<void (const juce::File&)> onFile;
    std::function<void()> onClear;

    void setState (const MicMatcherAudioProcessor::SlotState& s);

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    juce::String title, hint;
    juce::Colour accent;
    juce::Label titleLabel, infoLabel;
    juce::TextButton loadButton { "Load..." }, clearButton { "Clear" };
    double progress = 0.0;
    juce::ProgressBar progressBar { progress };
    std::unique_ptr<juce::FileChooser> chooser;
    bool dragOver = false;
    bool hasFile = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FileSlotComponent)
};

//==============================================================================
/** Shows the correction curve and the two long-term voice spectra. */
class CurveDisplay final : public juce::Component
{
public:
    void setData (const mm::Curve& c, double amount);
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

private:
    float xForHz (double hz) const;
    double hzForX (float x) const;
    float yForDb (double db) const;

    mm::Curve curve;
    double amount = 1.0;
    double dbRange = 12.0;
    juce::Rectangle<float> plot;
    juce::Point<float> mouse { -1.0f, -1.0f };
};

//==============================================================================
class MicMatcherAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                             private juce::Timer
{
public:
    explicit MicMatcherAudioProcessorEditor (MicMatcherAudioProcessor&);
    ~MicMatcherAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void exportIr();

    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using ComboAttachment  = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    struct Knob
    {
        juce::Slider slider { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow };
        juce::Label label;
        std::unique_ptr<SliderAttachment> attachment;
    };

    void setupKnob (Knob& k, const juce::String& paramId, const juce::String& name);

    MicMatcherAudioProcessor& processor;
    juce::LookAndFeel_V4 lnf;

    FileSlotComponent sourceSlot, targetSlot;
    juce::Label pairInfo;
    CurveDisplay display;

    Knob amount, maxBoost, lowLimit, highLimit, outGain;
    juce::ComboBox smoothing;
    juce::Label smoothingLabel;
    std::unique_ptr<ComboAttachment> smoothingAttachment;
    juce::ToggleButton levelMatch { "Level match" }, bypass { "Bypass" };
    std::unique_ptr<ButtonAttachment> levelMatchAttachment, bypassAttachment;
    juce::TextButton exportButton { "Export IR..." };
    std::unique_ptr<juce::FileChooser> exportChooser;

    int lastChange = -1;
    double lastAmount = -1.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MicMatcherAudioProcessorEditor)
};
