#pragma once
#include "PluginProcessor.h"
#include "Timeline.h"

class MadenciEditor : public juce::AudioProcessorEditor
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
    juce::ToggleButton linkBtn;
    juce::ComboBox seekBox;
    TimelineComponent timeline;
    juce::Label selLabel, toast, l1, l2;
    juce::Slider s1, s2;
    juce::TextButton delBtn { "Sil" }, dupBtn { "Duplicate" };
    juce::Rectangle<int> headerR, cardR;
    juce::Colour accent { Pal::stroke };

    void refreshPanel();
    void applyParam (int idx, float v);
    void showToast (const juce::String&);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MadenciEditor)
};
