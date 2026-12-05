#pragma once
#include "PluginProcessor.h"
#include "Timeline.h"

// Nota seçici (stutter / fan hızı): solda küçük etiket, yanında çipler
struct ChipBar : juce::Component
{
    juce::StringArray items;
    juce::String label;
    int sel = 0;
    juce::Colour col { Pal::accent };
    std::function<void (int)> onPick;

    juce::Rectangle<float> chips() const { return getLocalBounds().toFloat().withTrimmedLeft (label.isEmpty() ? 0.f : 46.f); }

    void paint (juce::Graphics& g) override
    {
        if (label.isNotEmpty())
        {
            g.setColour (Pal::dim);
            g.setFont (uiFont (11.f, true).withExtraKerningFactor (0.06f));
            g.drawText (label, getLocalBounds().withWidth (44), juce::Justification::centredLeft, false);
        }
        const auto c = chips();
        const float w = c.getWidth() / (float) juce::jmax (1, items.size());
        for (int i = 0; i < items.size(); ++i)
        {
            const auto r = juce::Rectangle<float> (c.getX() + w * (float) i, 0.f, w, (float) getHeight()).reduced (2.f);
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
        const auto c = chips();
        const int i = juce::jlimit (0, items.size() - 1, (int) (((float) e.x - c.getX()) / (c.getWidth() / (float) items.size())));
        if (i != sel) { sel = i; repaint(); if (onPick) onPick (i); }
    }
};

// Efekt kontrolleri kartı: sağdan hızlı, zıplayarak girer; kapanırken yine hızlıca çıkar. Timeline'ın sağ alt köşesinde, küçük yer kaplar.
class FxPanel : public juce::Component, private juce::Timer
{
public:
    juce::Colour accent { Pal::faint };
    juce::Label title;
    Knob k[4];                       // 0..2 efektin kendi kontrolleri, 3 FAN derinliği
    ChipBar notes, fanNotes;         // Stutter hızı / FAN hızı
    juce::TextButton panBtn;

    FxPanel()
    {
        title.setFont (uiFont (15.f, true));
        for (auto* c : std::initializer_list<juce::Component*> { &title, &notes, &fanNotes, &panBtn })
            addAndMakeVisible (c);
        for (auto& kn : k) addChildComponent (kn);
        panBtn.setButtonText ("PANBOIII");
        panBtn.getProperties().set ("primary", true);
        setVisible (false);
    }

    void setArea (juce::Rectangle<int> a)
    {
        area = a;
        if (isVisible() && open && ! isTimerRunning()) curX = restX();
        place();
    }
    void slideIn()  { go (true); }
    void slideOut() { go (false); }

    // içerik değişince (bölümler açılıp kapanınca) boyut / yerleşim yenilenir
    void relayout() { place(); resized(); repaint(); }

    void paint (juce::Graphics& g) override
    {
        const auto c = getLocalBounds().toFloat().reduced (1.f);
        juce::DropShadow (juce::Colours::black.withAlpha (0.5f), 22, { 0, 6 }).drawForPath (g, [&] { juce::Path p; p.addRoundedRectangle (c, 20.f); return p; }());
        g.setColour (Pal::card);
        g.fillRoundedRectangle (c, 20.f);
        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawRoundedRectangle (c.reduced (0.5f), 20.f, 1.f);
        g.setColour (accent);
        g.fillEllipse (c.getX() + 20.f, c.getY() + 26.f, 8.f, 8.f);
    }

    void resized() override
    {
        auto in = getLocalBounds().reduced (kPad, 14);
        auto row0 = in.removeFromTop (24);
        row0.removeFromLeft (20);
        title.setBounds (row0);
        in.removeFromTop (6);
        auto kr = in.removeFromTop (112);
        for (auto& kn : k) if (kn.isVisible()) { kn.setBounds (kr.removeFromLeft (84)); kr.removeFromLeft (10); }
        if (notes.isVisible())    notes.setBounds (in.removeFromTop (36).withTrimmedTop (4));
        if (fanNotes.isVisible()) fanNotes.setBounds (in.removeFromTop (36).withTrimmedTop (4));
        in.removeFromTop (6);
        panBtn.setBounds (in.removeFromTop (32));
    }

private:
    static constexpr int kW = 400, kPad = 18, kMargin = 14;
    juce::Rectangle<int> area;
    bool open = false;
    float curX = 0.f, fromX = 0.f;
    double t0 = 0.0;

    static double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }
    int wantedH() const { return 14 + 24 + 6 + 112 + (notes.isVisible() ? 36 : 0) + (fanNotes.isVisible() ? 36 : 0) + 6 + 32 + 14; }
    float restX() const { return (float) (area.getRight() - kW - kMargin); }
    float offX() const { return (float) area.getRight() + 12.f; }
    void place() { const int h = wantedH(); setBounds ((int) std::lround (curX), area.getBottom() - h - kMargin, kW, h); }

    void go (bool in)
    {
        if (in == open && isVisible()) return;
        if (! in && ! isVisible()) return;
        open = in;
        if (! isVisible()) { curX = offX(); setVisible (true); }
        fromX = curX; t0 = nowMs();
        startTimerHz (60);
    }

    // giriş: sönümlü yay (~%12 taşıp geri gelir), çıkış: kısa geri çekilip hızla kaçar
    void timerCallback() override
    {
        const float t = (float) juce::jlimit (0.0, 1.0, (nowMs() - t0) / (open ? 420.0 : 190.0));
        float e;
        if (t >= 1.f) e = 1.f;
        else if (open) e = 1.f - std::exp (-8.f * t) * std::cos (12.f * t);
        else e = 2.70158f * t * t * t - 1.70158f * t * t;   // easeInBack
        const float to = open ? restX() : offX();
        curX = fromX + (to - fromX) * e;
        place();
        if (t >= 1.f) { stopTimer(); if (! open) setVisible (false); }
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
    FxPanel panel;
    juce::TextEditor nameBox;
    juce::ComboBox seekBox;
    juce::TextButton scanBtn { "Tara" }, syncBtn;
    IconButton prevBtn, playBtn, loopBtn;
    juce::Label timeLabel, status;
    juce::Rectangle<int> barR;
    juce::String toastText;
    juce::uint32 toastUntil = 0;
    bool wasPlaying = false;

    void timerCallback() override;
    void refreshPanel();
    void syncValues();
    void applyParam (int idx, float v);
    void showToast (const juce::String&);
    void openSync();
    void openPan();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MadenciEditor)
};
