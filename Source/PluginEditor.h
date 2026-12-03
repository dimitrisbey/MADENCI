#pragma once
#include "PluginProcessor.h"
#include "Timeline.h"

class MadenciEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit MadenciEditor (MadenciProcessor&);
    ~MadenciEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    MadenciProcessor& proc;
    MadenciLook look;
    juce::TextEditor nameBox;
    juce::ToggleButton autoBtn;
    juce::ComboBox divBox;
    juce::ComboBox seekBox;
    TimelineComponent timeline;
    juce::Label selLabel, toast, l1, l2, l3;
    juce::Slider s1, s2;
    juce::TextButton delBtn { "Sil" }, dupBtn { "Duplicate" }, primeBtn;
    juce::Rectangle<int> headerR, cardR;
    juce::Colour accent { Pal::stroke };

    void timerCallback() override;
    void refreshPanel();
    void applyParam (int idx, float v);
    void showToast (const juce::String&);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MadenciEditor)
};
