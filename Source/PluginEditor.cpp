#include "PluginEditor.h"
#include <BinaryData.h>
#include <algorithm>

#if JUCE_WINDOWS
void spaceHookAdd (MadenciEditor&);
void spaceHookRemove (MadenciEditor&);
#else
inline void spaceHookAdd (MadenciEditor&) {}
inline void spaceHookRemove (MadenciEditor&) {}
#endif

// Otomasyon: efekt sesinin başından sonuna 64 noktalı eğri (pan ya da seviye). Fareyle çiz, çift tık = sıfırla.
// Pan: yukarı = sol, aşağı = sağ. Seviye: yukarı = yüksek, aşağı = sessiz, orta çizgi = ayarlı seviye.
struct AutoEditor : juce::Component
{
    std::shared_ptr<TrackState> st;
    int id;
    int kind;   // 0 pan, 1 seviye, 2 dry/wet
    bool isPan;
    juce::Colour col;
    float v[kPanN] = {};
    int last = -1;

    static const float* src (const Effect& e, int kind) { return kind == 0 ? e.pan : kind == 1 ? e.lvl : e.wc; }
    static float* dst (Effect& e, int kind) { return kind == 0 ? e.pan : kind == 1 ? e.lvl : e.wc; }

    AutoEditor (std::shared_ptr<TrackState> s, const Effect& e, int k) : st (std::move (s)), id (e.id), kind (k), isPan (k == 0), col (fxInfo (e.type).colour)
    {
        std::copy (src (e, k), src (e, k) + kPanN, v);
        setSize (360, 200);
    }

    float sgn() const { return isPan ? -1.f : 1.f; }   // pan'da yukarı = sol (-1)
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().withTrimmedTop (34.f).reduced (16.f, 12.f); }
    float yOf (float val) const { const auto r = plot(); return r.getCentreY() - sgn() * val * r.getHeight() * 0.5f; }

    void paint (juce::Graphics& g) override
    {
        const auto r = plot();
        g.setColour (Pal::text);
        g.setFont (uiFont (14.f, true).withExtraKerningFactor (0.12f));
        g.drawText (isPan ? juce::String ("PAN") : kind == 2 ? juce::String ("DRY/WET") : TR ("SEVİYE"), 16, 8, 140, 22, juce::Justification::centredLeft, false);
        g.setColour (Pal::dim);
        g.setFont (uiFont (11.f));
        g.drawText (TR ("Çiz · çift tık = sıfırla"), getLocalBounds().withTrimmedRight (16).withHeight (30), juce::Justification::centredRight, false);

        g.setColour (Pal::field);
        g.fillRoundedRectangle (r, 10.f);
        g.setColour (juce::Colours::white.withAlpha (0.12f));
        g.drawHorizontalLine ((int) r.getCentreY(), r.getX(), r.getRight());
        g.setColour (Pal::dim);
        g.setFont (uiFont (10.f, true));
        g.drawText (isPan ? TR ("SOL") : kind == 2 ? juce::String ("WET") : TR ("YÜKSEK"), r.reduced (8.f, 4.f).toNearestInt(), juce::Justification::topLeft, false);
        g.drawText (isPan ? TR ("SAĞ") : kind == 2 ? juce::String ("DRY") : TR ("SESSİZ"), r.reduced (8.f, 4.f).toNearestInt(), juce::Justification::bottomLeft, false);

        juce::Path line, fill;
        for (int i = 0; i < kPanN; ++i)
        {
            const float x = r.getX() + r.getWidth() * (float) i / (float) (kPanN - 1), y = yOf (v[i]);
            if (i == 0) { line.startNewSubPath (x, y); fill.startNewSubPath (x, r.getCentreY()); fill.lineTo (x, y); }
            else { line.lineTo (x, y); fill.lineTo (x, y); }
        }
        fill.lineTo (r.getRight(), r.getCentreY());
        fill.closeSubPath();
        g.setColour (juce::Colour (col).withAlpha (0.25f));
        g.fillPath (fill);
        g.setColour (juce::Colour (col).brighter (0.2f));
        g.strokePath (line, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void mouseDown (const juce::MouseEvent& e) override { FxHistory::get().beginGesture(); last = -1; draw (e.position); }   // çizim = tek Undo işlemi
    void mouseDrag (const juce::MouseEvent& e) override { draw (e.position); }
    void mouseUp (const juce::MouseEvent&) override { if (auto* h = FxHistory::peek()) h->endGesture(); }
    void mouseDoubleClick (const juce::MouseEvent&) override { std::fill (std::begin (v), std::end (v), 0.f); push(); }

    void draw (juce::Point<float> p)
    {
        const auto r = plot();
        const int i = juce::jlimit (0, kPanN - 1, juce::roundToInt ((p.x - r.getX()) / r.getWidth() * (float) (kPanN - 1)));
        float val = juce::jlimit (-1.f, 1.f, sgn() * (r.getCentreY() - p.y) / (r.getHeight() * 0.5f));
        if (std::abs (val) < 0.05f) val = 0.f;   // merkeze yapış
        const int from = last < 0 ? i : last;     // hızlı sürüklemede boşluk kalmasın: son noktadan doğrusal doldur
        const float v0 = last < 0 ? val : v[from];
        for (int k = juce::jmin (from, i); k <= juce::jmax (from, i); ++k)
            v[k] = from == i ? val : v0 + (val - v0) * (float) (k - from) / (float) (i - from);
        last = i;
        push();
    }

    void push()
    {
        editEffect (st, id, [this] (Effect& f) { std::copy (std::begin (v), std::end (v), dst (f, kind)); });
        repaint();
    }
};

MadenciEditor::MadenciEditor (MadenciProcessor& p)
    : AudioProcessorEditor (&p), proc (p), timeline (p.state)
{
    setLookAndFeel (&look);
    {   // loopMIDI portu otomatik seçilir; bulunamazsa son kullanılan çıkış
        auto& hs = HostSeek::get();
        if (! hs.isOpen())
            for (auto& d : hs.devices())
                if (d.containsIgnoreCase ("loopMIDI") && hs.open (d)) break;
        hs.restoreLast();
    }
    addAndMakeVisible (timeline);

    // transport
    prevBtn.icon = Icon::prev();  prevBtn.setTooltip (TR ("Başa dön (Home)"));
    playBtn.icon = Icon::play();  playBtn.setTooltip (TR ("Oynat / durdur (Boşluk)"));
    loopBtn.icon = Icon::loop();  loopBtn.setTooltip (TR ("Seçili efekti döngüye al"));
    loopBtn.setClickingTogglesState (true);
    prevBtn.onClick = [this] { timeline.seekTo (0.0); };
    playBtn.onClick = [this] { timeline.togglePlay(); };
    loopBtn.onClick = [this] { timeline.loopOn = loopBtn.getToggleState(); };
    undoBtn.icon = Icon::undo();  undoBtn.setTooltip (TR ("Geri al (Ctrl+Z)"));
    redoBtn.icon = Icon::redo();  redoBtn.setTooltip (TR ("İleri al (Ctrl+Y / Ctrl+Shift+Z)"));
    undoBtn.onClick = [this] { stepHistory (false); };
    redoBtn.onClick = [this] { stepHistory (true); };
    for (auto* b : { &prevBtn, &playBtn, &loopBtn, &undoBtn, &redoBtn }) addAndMakeVisible (b);

    // Boşluk her zaman transport'a gitsin: düğmeler odağı (ve Boşluk'la "tıklanmayı") kapmasın, odak editörde / timeline'da kalsın
    setWantsKeyboardFocus (true);
    for (auto* b : std::initializer_list<juce::Button*> { &prevBtn, &playBtn, &loopBtn, &undoBtn, &redoBtn, &scanBtn }) b->setWantsKeyboardFocus (false);
    spaceHookAdd (*this);

    timeLabel.setFont (monoFont (16.f));
    timeLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (timeLabel);

    scanBtn.setButtonText (TR ("Tara"));
    scanBtn.setTooltip (TR ("Bilinen tüm aralığı + görünen aralığı vokal duyulmadan baştan tarar; değişen / silinen yerlerin waveform'u güncellenir"));
    scanBtn.getProperties().set ("primary", true);
    scanBtn.onClick = [this] { if (timeline.busy()) timeline.cancelJob(); else timeline.scanView(); };
    addAndMakeVisible (scanBtn);

    // efekt kontrolleri (sağdan kayan kart)
    addChildComponent (panel);
    for (int i = 0; i < 3; ++i) panel.k[i].onValueChange = [this, i] { applyParam (i, (float) panel.k[i].getValue()); };
    panel.k[3].onValueChange = [this]
    {
        std::shared_ptr<TrackState> t; Effect e;
        const float v = (float) panel.k[3].getValue();
        if (timeline.getSelected (t, e)) timeline.modify (t, e.id, [v] (Effect& f) { f.fanDepth = v; });
    };
    for (int i = 0; i < kNumNotes; ++i) { if (i < kNumBasicNotes) panel.notes.items.add (noteDef (i).name); panel.fanNotes.items.add (noteDef (i).name); }
    panel.notes.label = "HIZ";
    panel.fanNotes.label = "FAN";
    panel.notes.onPick = [this] (int d)
    {
        std::shared_ptr<TrackState> t; Effect e;
        if (timeline.getSelected (t, e)) timeline.modify (t, e.id, [d] (Effect& f) { f.div = d; });
    };
    panel.fanNotes.onPick = [this] (int d)
    {
        std::shared_ptr<TrackState> t; Effect e;
        if (timeline.getSelected (t, e)) timeline.modify (t, e.id, [d] (Effect& f) { f.fanDiv = d; });
    };
    panel.k[4].onValueChange = [this]
    {
        std::shared_ptr<TrackState> t; Effect e;
        const float v = (float) panel.k[4].getValue() * 0.01f;
        if (timeline.getSelected (t, e)) timeline.modify (t, e.id, [v] (Effect& f) { f.panPos = v; });
    };
    panel.k[4].fmt = [] (double v)
    {
        const int a = juce::roundToInt (std::abs (v));
        return a == 0 ? juce::String ("C") : juce::String (v < 0 ? "L " : "R ") + juce::String (a) + "%";
    };

    auto bindFx = [this] (int ki, std::function<void (Effect&, float)> fn)
    {
        panel.k[ki].onValueChange = [this, ki, fn]
        {
            std::shared_ptr<TrackState> t; Effect e;
            const float v = (float) panel.k[ki].getValue();
            if (timeline.getSelected (t, e)) timeline.modify (t, e.id, [fn, v] (Effect& f) { fn (f, v); });
        };
    };
    bindFx (5, [] (Effect& f, float v) { f.mode = juce::jlimit (0, 3, juce::roundToInt (v)); });
    bindFx (6, [] (Effect& f, float v) { f.wet = juce::jlimit (0.f, 1.f, v * 0.01f); });
    bindFx (7, [] (Effect& f, float v) { f.pingPong = v > 0.5f; });
    bindFx (8, [] (Effect& f, float v) { f.fanSmooth = v; });
    panel.k[5].fmt = [] (double v) { return juce::String (kRevModeNames[juce::jlimit (0, 3, juce::roundToInt (v))]); };
    panel.k[7].fmt = [] (double v) { return TR (v > 0.5 ? "AÇIK" : "KAPALI"); };
    panel.k[7].toggle = true;

    for (auto* l : { &status, &timeLabel }) addAndMakeVisible (l);
    status.setJustificationType (juce::Justification::centredRight);
    status.setFont (uiFont (12.f));

    timeline.onSelectionChanged = [this] { refreshPanel(); };
    timeline.onNoSeekOutput = [this] { showToast (TR ("loopMIDI portu bulunamadı. loopMIDI'yi başlatıp pencereyi yeniden aç.")); };
    seenRev = FxHistory::get().revision();
    refreshPanel();
    timerCallback();
    startTimerHz (15);

    setSize (1120, 680);
    setResizable (true, true);
    setResizeLimits (980, 520, 2400, 1400);
}

MadenciEditor::~MadenciEditor() { spaceHookRemove (*this); stopTimer(); setLookAndFeel (nullptr); }

bool MadenciEditor::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::spaceKey) return timeline.handleSpace();   // metin kutusu Boşluk'u zaten kendi tüketir, buraya gelmez

    // Ctrl+Z geri al, Ctrl+Y / Ctrl+Shift+Z ileri al (macOS'ta Cmd). Yapılacak bir şey yoksa tuş tüketilmez, DAW'ın kendi Undo'su çalışır.
    const auto m = k.getModifiers();
    const int c = k.getKeyCode() < 256 ? (int) juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) k.getKeyCode()) : 0;
    if (m.isCommandDown() && ! m.isAltDown())
    {
        if (c == 'z') return stepHistory (m.isShiftDown());
        if (c == 'y' && ! m.isShiftDown()) return stepHistory (true);
    }
    return false;
}

bool MadenciEditor::stepHistory (bool redo)
{
    auto& h = FxHistory::get();
    if (redo ? ! h.canRedo() : ! h.canUndo()) return false;
    if (juce::ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown()) return true;   // sürükleme sürerken geçmişe dokunma (tuşu yine de tüket)
    if (! (redo ? h.redo() : h.undo())) return false;
    seenRev = h.revision();
    timeline.historyApplied();
    return true;
}

void MadenciEditor::showToast (const juce::String& m)
{
    toastText = m;
    toastUntil = juce::Time::getMillisecondCounter() + 6000;
}

void MadenciEditor::openAuto (int kind, juce::Component& src)
{
    std::shared_ptr<TrackState> t; Effect e;
    if (timeline.getSelected (t, e))
        juce::CallOutBox::launchAsynchronously (std::make_unique<AutoEditor> (t, e, kind), src.getScreenBounds(), nullptr);
}

void MadenciEditor::applyParam (int idx, float v)
{
    std::shared_ptr<TrackState> t; Effect e;
    if (timeline.getSelected (t, e))
        timeline.modify (t, e.id, [idx, v] (Effect& f) { setParam (f, idx, v); });
}

// Seçime göre kartın içeriği ve görünen bölümleri; seçim yoksa kart (içeriğini koruyarak) çıkar
void MadenciEditor::refreshPanel()
{
    std::shared_ptr<TrackState> t; Effect e;
    if (! timeline.getSelected (t, e) || timeline.selectionCount() > 1) { panel.slideOut(); return; }   // çoklu seçimde kart kapalı

    const auto& fi = fxInfo (e.type);
    panel.accent = juce::Colour (fi.colour);
    panel.title.setText (TR (fi.name) + "   " + t->displayName(), juce::dontSendNotification);
    auto setup = [] (Knob& k, const ParamDef& d, juce::Colour col)
    {
        k.col = col;
        k.name = TR (d.name);
        k.icon = Icon::forParam (TR (d.name));
        k.setSkewFactor (1.0);
        k.setRange (d.mn, d.mx, d.step);
        k.setDoubleClickReturnValue (true, d.def);
        k.decimals = d.step >= 1.f ? 0 : d.step >= 0.1f ? 1 : 2;
        k.suffix = d.unit != nullptr ? TR (d.unit) : juce::String();
    };
    for (int i = 0; i < 3; ++i)
    {
        panel.k[i].setVisible (i < fi.n);
        if (i < fi.n) setup (panel.k[i], fi.p[i], panel.accent);
    }
    panel.k[3].setVisible (e.fan);
    setup (panel.k[3], kFanDepth, juce::Colour (fxInfo (Fan).colour));
    {
        static const ParamDef panDef { "Pan", -100.f, 100.f, 0.f, 1.f };
        panel.k[4].setVisible (true);
        setup (panel.k[4], panDef, panel.accent);
        for (auto& kn : panel.k) kn.onRightClick = nullptr;
        const int li = fi.n - 1;   // Seviye her efektin son kontrolü
        panel.k[li].onRightClick = [this, li] { openAuto (1, panel.k[li]); };
        panel.k[4].onRightClick = [this] { openAuto (0, panel.k[4]); };
        panel.k[6].onRightClick = [this] { openAuto (2, panel.k[6]); };
    }
    panel.k[5].setVisible (e.type == ReverseReverb);
    setup (panel.k[5], kRevMode, panel.accent);
    panel.k[6].setVisible (true);
    setup (panel.k[6], kDryWet, panel.accent);
    panel.k[7].setVisible (e.type == Delay);
    setup (panel.k[7], kPingPong, panel.accent);
    panel.k[7].setScrollWheelEnabled (false);
    panel.k[8].setVisible (e.fan);
    setup (panel.k[8], kFanSmooth, juce::Colour (fxInfo (Fan).colour));
    panel.k[8].setSkewFactorFromMidPoint (40.0);
    panel.notes.setVisible (e.type == Stutter || e.type == Delay);
    panel.notes.label = e.type == Delay ? TR ("SÜRE") : juce::String ("HIZ");
    panel.notes.col = panel.accent;
    panel.notes.sel = e.div;
    panel.fanNotes.setVisible (e.fan);
    panel.fanNotes.col = juce::Colour (fxInfo (Fan).colour);
    panel.fanNotes.sel = e.fanDiv;
    syncValues();
    panel.relayout();
    panel.slideIn();
}

// Dışarıdan değişen değerler (ör. timeline'da Tape Stop uzunluğunu sürüklemek) kartta da görünsün
void MadenciEditor::syncValues()
{
    std::shared_ptr<TrackState> t; Effect e;
    if (! timeline.getSelected (t, e)) return;
    for (int i = 0; i < fxInfo (e.type).n; ++i)
        if (! panel.k[i].isMouseButtonDown()) panel.k[i].setValue (getParam (e, i), juce::dontSendNotification);
    if (! panel.k[3].isMouseButtonDown()) panel.k[3].setValue (e.fanDepth, juce::dontSendNotification);
    if (! panel.k[4].isMouseButtonDown()) panel.k[4].setValue (e.panPos * 100.f, juce::dontSendNotification);
    if (! panel.k[5].isMouseButtonDown()) panel.k[5].setValue (e.mode, juce::dontSendNotification);
    if (! panel.k[6].isMouseButtonDown()) panel.k[6].setValue (e.wet * 100.f, juce::dontSendNotification);
    if (! panel.k[7].isMouseButtonDown()) panel.k[7].setValue (e.pingPong ? 1.0 : 0.0, juce::dontSendNotification);
    if (! panel.k[8].isMouseButtonDown()) panel.k[8].setValue (e.fanSmooth, juce::dontSendNotification);
    if (panel.notes.sel != e.div) { panel.notes.sel = e.div; panel.notes.repaint(); }
    if (panel.fanNotes.sel != e.fanDiv) { panel.fanNotes.sel = e.fanDiv; panel.fanNotes.repaint(); }
}

void MadenciEditor::timerCallback()
{
    auto& hist = FxHistory::get();
    hist.flushStale();
    if (hist.revision() != seenRev) { seenRev = hist.revision(); timeline.historyApplied(); }   // başka bir instance'ın penceresinden yapılan undo / redo
    undoBtn.setEnabled (hist.canUndo());
    redoBtn.setEnabled (hist.canRedo());

    syncValues();

    const double t = timeline.shownTime();
    const int ts = (int) t;
    timeLabel.setText (juce::String (ts / 60) + ":" + juce::String::formatted ("%02d", ts % 60), juce::dontSendNotification);

    const bool pl = timeline.isPlayingNow();
    if (pl != wasPlaying) { wasPlaying = pl; playBtn.icon = pl ? Icon::stop() : Icon::play(); playBtn.repaint(); }

    const auto now = juce::Time::getMillisecondCounter();
    auto s = timeline.jobText();
    const bool busy = timeline.busy();
    if (s.isEmpty() && now < toastUntil) s = toastText;
    status.setColour (juce::Label::textColourId, busy ? Pal::accent.brighter (0.3f) : Pal::warn);
    status.setText (s, juce::dontSendNotification);
    scanBtn.setButtonText (busy ? TR ("Durdur") : TR ("Tara"));
}

void MadenciEditor::paint (juce::Graphics& g)
{
    g.fillAll (Pal::bg);

    g.setColour (Pal::panel);
    g.fillRect (barR);
    g.setColour (Pal::line);
    g.drawHorizontalLine (barR.getBottom() - 1, 0.f, (float) getWidth());

    // logo: sadece yazı, gömülü Russo One fontu
    static const juce::Typeface::Ptr tf = juce::Typeface::createSystemTypefaceFor (BinaryData::RussoOne_ttf, BinaryData::RussoOne_ttfSize);
    g.setFont (juce::Font (juce::FontOptions (tf).withHeight (26.f)).withExtraKerningFactor (0.12f));
    g.setGradientFill (juce::ColourGradient (juce::Colours::white, 18.f, 14.f, Pal::wave, 18.f, 42.f, false));
    g.drawText ("MADENCI", 18, 12, 150, 32, juce::Justification::centredLeft, false);
}

void MadenciEditor::resized()
{
    auto a = getLocalBounds();
    barR = a.removeFromTop (56);
    auto top = barR.reduced (16, 11);
    top.removeFromLeft (150 + 24);
    prevBtn.setBounds (top.removeFromLeft (34));
    top.removeFromLeft (4);
    playBtn.setBounds (top.removeFromLeft (38));
    top.removeFromLeft (4);
    loopBtn.setBounds (top.removeFromLeft (34));
    top.removeFromLeft (12);
    undoBtn.setBounds (top.removeFromLeft (34));
    top.removeFromLeft (4);
    redoBtn.setBounds (top.removeFromLeft (34));
    top.removeFromLeft (12);
    timeLabel.setBounds (top.removeFromLeft (60));

    scanBtn.setBounds (top.removeFromRight (70));

    status.setBounds (460, 11, juce::jmax (0, getWidth() - 460 - 16 - 70 - 8), 34);

    timeline.setBounds (a);
    panel.setArea (a);
}

#if JUCE_WINDOWS
// FL Studio, wrapper'da "plugin tuşları host'tan önce işlesin" kapalıyken Boşluk'u plugin penceresine hiç iletmeden kendi transport'una çevirir
// (DAW kendi konumundan oynatır). Thread düzeyinde WH_KEYBOARD kancası tuşu host'un mesaj işleyicilerinden ÖNCE görür:
// odak bizim penceredeyken Boşluk'u biz alıp yutarız, başka pencerede odak varsa dokunmayız.
// shortcut: host global (WH_KEYBOARD_LL) kanca kullanıyorsa onu geçemeyiz; o durumda wrapper'daki o seçenek açılmalı.
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace
{
    std::vector<MadenciEditor*> gHooked;   // sadece message thread (kanca da orada çalışır)
    HHOOK gHook = nullptr;
    int gHistKey = 0;   // kancanın yuttuğu Undo / Redo tuşu (bırakılması da yutulur)

    LRESULT CALLBACK spaceHookProc (int code, WPARAM wp, LPARAM lp)
    {
        const bool up = (lp & (1u << 31)) != 0, repeat = (lp & (1u << 30)) != 0;
        if (code == HC_ACTION && wp == VK_SPACE)
            for (auto* e : gHooked)
                if (e->wantsSpace())
                {
                    if (! up && ! repeat)   // ilk basış; tekrar ve bırakma sadece yutulur
                        juce::MessageManager::callAsync ([w = juce::Component::SafePointer<MadenciEditor> (e)] { if (w != nullptr) w->spaceFromHook(); });
                    return 1;
                }

        // Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z: sadece odak bizim penceredeyse VE geri alınacak / ileri alınacak bir şey varsa yutulur; yoksa DAW'a gider
        if (code == HC_ACTION && (wp == 'Z' || wp == 'Y'))
        {
            if (up && gHistKey == (int) wp) { gHistKey = 0; return 1; }   // yuttuğumuz tuşun bırakılması da yutulur
            if (! up && (GetKeyState (VK_CONTROL) & 0x8000) && ! (GetKeyState (VK_MENU) & 0x8000))
            {
                const bool redo = wp == 'Y' || (GetKeyState (VK_SHIFT) & 0x8000) != 0;
                for (auto* e : gHooked)
                    if (e->wantsSpace() && e->canStepHistory (redo))
                    {
                        gHistKey = (int) wp;
                        juce::MessageManager::callAsync ([w = juce::Component::SafePointer<MadenciEditor> (e), redo] { if (w != nullptr) w->historyFromHook (redo); });
                        return 1;
                    }
            }
        }
        return CallNextHookEx (nullptr, code, wp, lp);
    }
}

bool MadenciEditor::wantsSpace() const
{
    if (dynamic_cast<juce::TextInputTarget*> (juce::Component::getCurrentlyFocusedComponent()) != nullptr) return false;   // yeniden adlandırma kutusu Boşluk'u kullanır
    auto* peer = getPeer();
    if (peer == nullptr) return false;
    auto* me = (HWND) peer->getNativeHandle();
    auto* f = GetFocus();
    return f != nullptr && (f == me || IsChild (me, f));
}

void spaceHookAdd (MadenciEditor& e)
{
    gHooked.push_back (&e);
    if (gHook == nullptr) gHook = SetWindowsHookExW (WH_KEYBOARD, spaceHookProc, nullptr, GetCurrentThreadId());
}

void spaceHookRemove (MadenciEditor& e)
{
    gHooked.erase (std::remove (gHooked.begin(), gHooked.end(), &e), gHooked.end());
    if (gHooked.empty() && gHook != nullptr) { UnhookWindowsHookEx (gHook); gHook = nullptr; }
}
#endif
