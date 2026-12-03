#pragma once
#include "PluginProcessor.h"
#include "Timeline.h"

class MadenciEditor : public juce::AudioProcessorEditor
{
public:
    explicit MadenciEditor (MadenciProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    MadenciProcessor& proc;
    juce::TextEditor nameBox;
    juce::ToggleButton linkBtn;
    TimelineComponent timeline;
    juce::Label selLabel, l1, l2;
    juce::Slider s1, s2;
    juce::TextButton delBtn { "Sil" }, dupBtn { "Duplicate" };

    void refreshPanel();
    void applyParam (int idx, float v);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MadenciEditor)
};
