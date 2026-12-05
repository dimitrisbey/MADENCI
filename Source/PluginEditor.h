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
    Knob k[9];                       // 0..2 efektin kendi kontrolleri (sonuncusu Seviye), 3 FAN derinliği, 4 Pan, 5 Reverb modu, 6 Dry/Wet, 7 Ping Pong, 8 FAN yumuşatma
    ChipBar notes, fanNotes;         // Stutter hızı / FAN hızı

    FxPanel()
    {
        title.setFont (uiFont (15.f, true));
        for (auto* c : std::initializer_list<juce::Component*> { &title, &notes, &fanNotes })
            addAndMakeVisible (c);
        for (auto& kn : k) addChildComponent (kn);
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
    void relayout() { if (isVisible() && open && ! isTimerRunning()) curX = restX(); place(); resized(); repaint(); }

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
        for (int i : { 0, 1, 2, 5, 7, 4, 6, 3, 8 }) if (k[i].isVisible()) { k[i].setBounds (kr.removeFromLeft (84)); kr.removeFromLeft (10); }   // Seviye'nin yanında Pan
        if (notes.isVisible())    notes.setBounds (in.removeFromTop (36).withTrimmedTop (4));
        if (fanNotes.isVisible()) fanNotes.setBounds (in.removeFromTop (36).withTrimmedTop (4));
    }

private:
    static constexpr int kPad = 18, kMargin = 14;
    juce::Rectangle<int> area;
    bool open = false;
    float curX = 0.f, fromX = 0.f;
    double t0 = 0.0;

    static double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }
    int wantedW() const { int n = 0; for (auto& kn : k) if (kn.isVisible()) ++n; return juce::jmax (520, 2 * kPad + n * 94 - 10); }
    int wantedH() const { return 14 + 24 + 6 + 112 + (notes.isVisible() ? 36 : 0) + (fanNotes.isVisible() ? 36 : 0) + 14; }
    float restX() const { return (float) (area.getRight() - wantedW() - kMargin); }
    float offX() const { return (float) area.getRight() + 12.f; }
    void place() { const int h = wantedH(); setBounds ((int) std::lround (curX), area.getBottom() - h - kMargin, wantedW(), h); }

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
    bool keyPressed (const juce::KeyPress&) override;   // timeline dışında (düğme, panel, boş alan) odak olsa da Boşluk transport'u çalıştırır

    bool stepHistory (bool redo);                        // Undo / Redo; yapılacak bir şey yoksa false (tuş DAW'a kalır)

   #if JUCE_WINDOWS
    bool wantsSpace() const;                             // host klavye kancası için: odak bu editör penceresinde mi (ve bir metin kutusu değil mi)
    void spaceFromHook() { timeline.handleSpace(); }
    bool canStepHistory (bool redo) const { auto& h = FxHistory::get(); return redo ? h.canRedo() : h.canUndo(); }
    void historyFromHook (bool redo) { stepHistory (redo); }
   #endif

private:
    MadenciProcessor& proc;
    MadenciLook look;
    juce::TooltipWindow tooltip { this, 450 };
    TimelineComponent timeline;
    FxPanel panel;
    juce::TextButton scanBtn { "Tara" };
    IconButton prevBtn, playBtn, loopBtn, undoBtn, redoBtn;
    juce::Label timeLabel, status;
    juce::Rectangle<int> barR;
    juce::String toastText;
    juce::uint32 toastUntil = 0;
    bool wasPlaying = false;
    unsigned seenRev = 0;

    void timerCallback() override;
    void refreshPanel();
    void syncValues();
    void applyParam (int idx, float v);
    void showToast (const juce::String&);
    void openAuto (int kind, juce::Component& src);   // kind: 0 pan, 1 seviye, 2 dry/wet

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MadenciEditor)
};
