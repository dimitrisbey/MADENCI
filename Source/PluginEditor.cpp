#include "PluginEditor.h"
#include <BinaryData.h>

// Otomasyon: efekt sesinin başından sonuna 64 noktalı eğri (pan ya da seviye). Fareyle çiz, çift tık = sıfırla.
// Pan: yukarı = sol, aşağı = sağ. Seviye: yukarı = yüksek, aşağı = sessiz, orta çizgi = ayarlı seviye.
struct AutoEditor : juce::Component
{
    std::shared_ptr<TrackState> st;
    int id;
    bool isPan;
    juce::Colour col;
    float v[kPanN] = {};
    int last = -1;

    AutoEditor (std::shared_ptr<TrackState> s, const Effect& e, bool pan) : st (std::move (s)), id (e.id), isPan (pan), col (fxInfo (e.type).colour)
    {
        std::copy (pan ? std::begin (e.pan) : std::begin (e.lvl), pan ? std::end (e.pan) : std::end (e.lvl), v);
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
        g.drawText (isPan ? juce::String ("PAN") : TR ("SEVİYE"), 16, 8, 140, 22, juce::Justification::centredLeft, false);
        g.setColour (Pal::dim);
        g.setFont (uiFont (11.f));
        g.drawText (TR ("Çiz · çift tık = sıfırla"), getLocalBounds().withTrimmedRight (16).withHeight (30), juce::Justification::centredRight, false);

        g.setColour (Pal::field);
        g.fillRoundedRectangle (r, 10.f);
        g.setColour (juce::Colours::white.withAlpha (0.12f));
        g.drawHorizontalLine ((int) r.getCentreY(), r.getX(), r.getRight());
        g.setColour (Pal::dim);
        g.setFont (uiFont (10.f, true));
        g.drawText (isPan ? TR ("SOL") : TR ("YÜKSEK"), r.reduced (8.f, 4.f).toNearestInt(), juce::Justification::topLeft, false);
        g.drawText (isPan ? TR ("SAĞ") : TR ("SESSİZ"), r.reduced (8.f, 4.f).toNearestInt(), juce::Justification::bottomLeft, false);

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

    void mouseDown (const juce::MouseEvent& e) override { last = -1; draw (e.position); }
    void mouseDrag (const juce::MouseEvent& e) override { draw (e.position); }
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
        editEffect (st, id, [this] (Effect& f) { std::copy (std::begin (v), std::end (v), isPan ? f.pan : f.lvl); });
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
    for (auto* b : { &prevBtn, &playBtn, &loopBtn }) addAndMakeVisible (b);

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
    for (int i = 0; i < kNumNotes; ++i) { panel.notes.items.add (noteDef (i).name); panel.fanNotes.items.add (noteDef (i).name); }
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

    for (auto* l : { &status, &timeLabel }) addAndMakeVisible (l);
    status.setJustificationType (juce::Justification::centredRight);
    status.setFont (uiFont (12.f));

    timeline.onSelectionChanged = [this] { refreshPanel(); };
    timeline.onNoSeekOutput = [this] { showToast (TR ("loopMIDI portu bulunamadı. loopMIDI'yi başlatıp pencereyi yeniden aç.")); };
    refreshPanel();
    timerCallback();
    startTimerHz (15);

    setSize (1120, 680);
    setResizable (true, true);
    setResizeLimits (980, 520, 2400, 1400);
}

MadenciEditor::~MadenciEditor() { stopTimer(); setLookAndFeel (nullptr); }

void MadenciEditor::showToast (const juce::String& m)
{
    toastText = m;
    toastUntil = juce::Time::getMillisecondCounter() + 6000;
}

void MadenciEditor::openAuto (bool pan, juce::Component& src)
{
    std::shared_ptr<TrackState> t; Effect e;
    if (timeline.getSelected (t, e))
        juce::CallOutBox::launchAsynchronously (std::make_unique<AutoEditor> (t, e, pan), src.getScreenBounds(), nullptr);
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
    if (! timeline.getSelected (t, e)) { panel.slideOut(); return; }

    const auto& fi = fxInfo (e.type);
    panel.accent = juce::Colour (fi.colour);
    panel.title.setText (TR (fi.name) + "   " + t->displayName(), juce::dontSendNotification);
    auto setup = [] (Knob& k, const ParamDef& d, juce::Colour col)
    {
        k.col = col;
        k.name = TR (d.name);
        k.icon = Icon::forParam (TR (d.name));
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
        panel.k[li].onRightClick = [this, li] { openAuto (false, panel.k[li]); };
        panel.k[4].onRightClick = [this] { openAuto (true, panel.k[4]); };
    }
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
    if (panel.notes.sel != e.div) { panel.notes.sel = e.div; panel.notes.repaint(); }
    if (panel.fanNotes.sel != e.fanDiv) { panel.fanNotes.sel = e.fanDiv; panel.fanNotes.repaint(); }
}

void MadenciEditor::timerCallback()
{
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
    timeLabel.setBounds (top.removeFromLeft (60));

    scanBtn.setBounds (top.removeFromRight (70));

    status.setBounds (376, 11, juce::jmax (0, getWidth() - 376 - 16 - 70 - 8), 34);

    timeline.setBounds (a);
    panel.setArea (a);
}
