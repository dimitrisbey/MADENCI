#pragma once
#include "PluginProcessor.h"
#include "Timeline.h"

// Nota seçici (stutter hızı): yan yana çipler
struct ChipBar : juce::Component
{
    juce::StringArray items;
    int sel = 0;
    juce::Colour col { Pal::accent };
    std::function<void (int)> onPick;

    void paint (juce::Graphics& g) override
    {
        const float w = (float) getWidth() / (float) juce::jmax (1, items.size());
        for (int i = 0; i < items.size(); ++i)
        {
            const auto r = juce::Rectangle<float> (w * (float) i, 0.f, w, (float) getHeight()).reduced (2.f);
            const bool on = i == sel;
            g.setColour (on ? col : Pal::field);
            g.fillRoundedRectangle (r, 8.f);
            g.setColour (on ? Pal::bg : Pal::dim);
            g.setFont (uiFont (12.f, true));
            g.drawText (items[i], r.toNearestInt(), juce::Justification::centred);
        }
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        const int i = juce::jlimit (0, items.size() - 1, (int) ((float) e.x / ((float) getWidth() / (float) items.size())));
        if (i != sel) { sel = i; repaint(); if (onPick) onPick (i); }
    }
};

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
    juce::TooltipWindow tooltip { this, 450 };
    TimelineComponent timeline;
    juce::TextEditor nameBox;
    juce::ComboBox seekBox;
    juce::ToggleButton autoBtn;
    juce::TextButton scanBtn { "Tara" }, syncBtn, primeBtn { "Şimdi tara" };
    IconButton prevBtn, playBtn, loopBtn, listenBtn, dupBtn, delBtn;
    ChipBar notes;
    juce::Label timeLabel, status, selLabel, l1, l2, info;
    juce::Slider s1, s2;
    juce::Rectangle<int> barR, cardR;
    juce::Colour accent { Pal::faint };
    juce::String toastText;
    juce::uint32 toastUntil = 0;
    bool wasPlaying = false;

    void timerCallback() override;
    void refreshPanel();
    void applyParam (int idx, float v);
    void showToast (const juce::String&);
    void openSync();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MadenciEditor)
};
