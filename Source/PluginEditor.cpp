#include "PluginEditor.h"

// Senkron kalibrasyonu: çalarken her saniyede bir tık + imleç parlaması; ikisi aynı anda görünene kadar ayarla
struct SyncPanel : juce::Component
{
    std::shared_ptr<TrackState> st;
    juce::Slider slider;
    juce::ToggleButton calib { "Kalibrasyon tıkı" };
    juce::Label help;

    explicit SyncPanel (std::shared_ptr<TrackState> s) : st (std::move (s))
    {
        slider.setSliderStyle (juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 22);
        slider.setRange (0.0, 500.0, 1.0);
        slider.setTextValueSuffix (" ms");
        slider.setValue (Settings::get().syncMs.load(), juce::dontSendNotification);
        slider.onValueChange = [this] { Settings::get().syncMs = slider.getValue(); };
        slider.onDragEnd = [] { Settings::get().save(); };
        addAndMakeVisible (slider);

        calib.setButtonText (TR ("Kalibrasyon tıkı"));
        calib.setToggleState (st->calib.load(), juce::dontSendNotification);
        calib.onClick = [this] { st->calib = calib.getToggleState(); };
        addAndMakeVisible (calib);

        help.setFont (uiFont (12.f));
        help.setColour (juce::Label::textColourId, Pal::dim);
        help.setJustificationType (juce::Justification::topLeft);
        help.setText (TR ("Önce parçayı oynat, sonra tıkı aç. Her saniyede bir tık sesi gelir ve imleç sarı parlar. "
                          "Parlama sesten ÖNCE görünüyorsa değeri artır, sonra görünüyorsa azalt. Ayar tüm MADENCI pencerelerinde ortaktır."),
                      juce::dontSendNotification);
        addAndMakeVisible (help);
        setSize (340, 150);
    }
    ~SyncPanel() override { st->calib = false; }

    void resized() override
    {
        auto a = getLocalBounds().reduced (16, 14);
        slider.setBounds (a.removeFromTop (26));
        a.removeFromTop (6);
        calib.setBounds (a.removeFromTop (24));
        a.removeFromTop (6);
        help.setBounds (a);
    }
};

// PANBOIII: efekt sesinin başından sonuna pan eğrisi. Fareyle çiz, çift tık = sıfırla (merkez). Yukarı = sağ, aşağı = sol.
struct PanEditor : juce::Component
{
    std::shared_ptr<TrackState> st;
    int id;
    juce::Colour col;
    float v[kPanN] = {};
    int last = -1;

    PanEditor (std::shared_ptr<TrackState> s, const Effect& e) : st (std::move (s)), id (e.id), col (fxInfo (e.type).colour)
    {
        std::copy (std::begin (e.pan), std::end (e.pan), v);
        setSize (360, 200);
    }

    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().withTrimmedTop (34.f).reduced (16.f, 12.f); }
    float yOf (float val) const { const auto r = plot(); return r.getCentreY() - val * r.getHeight() * 0.5f; }

    void paint (juce::Graphics& g) override
    {
        const auto r = plot();
        g.setColour (Pal::text);
        g.setFont (uiFont (14.f, true).withExtraKerningFactor (0.12f));
        g.drawText ("PANBOIII", 16, 8, 140, 22, juce::Justification::centredLeft, false);
        g.setColour (Pal::dim);
        g.setFont (uiFont (11.f));
        g.drawText (TR ("Çiz · çift tık = sıfırla"), getLocalBounds().withTrimmedRight (16).withHeight (30), juce::Justification::centredRight, false);

        g.setColour (Pal::field);
        g.fillRoundedRectangle (r, 10.f);
        g.setColour (juce::Colours::white.withAlpha (0.12f));
        g.drawHorizontalLine ((int) r.getCentreY(), r.getX(), r.getRight());
        g.setColour (Pal::dim);
        g.setFont (uiFont (10.f, true));
        g.drawText (TR ("SAĞ"), r.reduced (8.f, 4.f).toNearestInt(), juce::Justification::topLeft, false);
        g.drawText (TR ("SOL"), r.reduced (8.f, 4.f).toNearestInt(), juce::Justification::bottomLeft, false);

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
        float val = juce::jlimit (-1.f, 1.f, (r.getCentreY() - p.y) / (r.getHeight() * 0.5f));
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
        editEffect (st, id, [this] (Effect& f) { std::copy (std::begin (v), std::end (v), f.pan); });
        repaint();
    }
};

MadenciEditor::MadenciEditor (MadenciProcessor& p)
    : AudioProcessorEditor (&p), proc (p), timeline (p.state)
{
    setLookAndFeel (&look);
    HostSeek::get().restoreLast();   // son seçilen MIDI çıkışı yeni instance'ta da açık gelsin
    addAndMakeVisible (timeline);

    nameBox.setText (proc.state->name, false);
    nameBox.setIndents (10, 6);
    nameBox.setFont (uiFont (13.f));
    nameBox.onTextChange = [this] { proc.state->name = nameBox.getText(); };
    addAndMakeVisible (nameBox);

    // MIDI çıkışı (loopMIDI): host'a konum / oynat / durdur komutları MMC ile gider
    seekBox.addItem (TR ("MIDI: kapalı"), 1);
    int id = 2;
    for (auto& d : HostSeek::get().devices()) seekBox.addItem (TR ("MIDI → ") + d, id++);
    {
        const auto cur = HostSeek::get().current();
        seekBox.setSelectedId (1, juce::dontSendNotification);
        for (int i = 0; i < seekBox.getNumItems(); ++i)
            if (cur.isNotEmpty() && seekBox.getItemText (i).endsWith (cur)) seekBox.setSelectedItemIndex (i, juce::dontSendNotification);
    }
    seekBox.onChange = [this]
    {
        const int i = seekBox.getSelectedItemIndex();
        if (seekBox.getSelectedId() == 1) { HostSeek::get().open ({}); return; }
        const auto name = seekBox.getItemText (i).fromFirstOccurrenceOf (TR ("MIDI → "), false, false);
        if (! HostSeek::get().open (name)) { showToast (TR ("Çıkış açılamadı.")); seekBox.setSelectedId (1, juce::dontSendNotification); }
    };
    addAndMakeVisible (seekBox);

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
    scanBtn.setTooltip (TR ("Görünen aralığı baştan sona oynatıp tüm vokalin waveform'unu önceden çıkarır"));
    scanBtn.getProperties().set ("primary", true);
    scanBtn.onClick = [this] { if (timeline.busy()) timeline.cancelJob(); else timeline.scanView(); };
    addAndMakeVisible (scanBtn);

    syncBtn.setTooltip (TR ("İmleç / ses senkronu"));
    syncBtn.onClick = [this] { openSync(); };
    addAndMakeVisible (syncBtn);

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
    panel.panBtn.onClick = [this] { openPan(); };

    for (auto* l : { &status, &timeLabel }) addAndMakeVisible (l);
    status.setJustificationType (juce::Justification::centredRight);
    status.setFont (uiFont (12.f));

    timeline.onSelectionChanged = [this] { refreshPanel(); };
    timeline.onNoSeekOutput = [this] { showToast (TR ("Sağ üstten MIDI çıkışını seç (loopMIDI portu + Studio One MMC).")); };
    refreshPanel();
    timerCallback();
    startTimerHz (15);

    setSize (1120, 680);
    setResizable (true, true);
    setResizeLimits (980, 520, 2400, 1400);
}

MadenciEditor::~MadenciEditor() { stopTimer(); setLookAndFeel (nullptr); }

void MadenciEditor::openSync()
{
    auto panel = std::make_unique<SyncPanel> (proc.state);
    juce::CallOutBox::launchAsynchronously (std::move (panel), syncBtn.getScreenBounds(), nullptr);
}

void MadenciEditor::showToast (const juce::String& m)
{
    toastText = m;
    toastUntil = juce::Time::getMillisecondCounter() + 6000;
}

void MadenciEditor::openPan()
{
    std::shared_ptr<TrackState> t; Effect e;
    if (timeline.getSelected (t, e))
        juce::CallOutBox::launchAsynchronously (std::make_unique<PanEditor> (t, e), panel.panBtn.getScreenBounds(), nullptr);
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
    panel.notes.setVisible (e.type == Stutter);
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
    if (panel.notes.sel != e.div) { panel.notes.sel = e.div; panel.notes.repaint(); }
    if (panel.fanNotes.sel != e.fanDiv) { panel.fanNotes.sel = e.fanDiv; panel.fanNotes.repaint(); }
}

void MadenciEditor::timerCallback()
{
    syncValues();
    if (! nameBox.hasKeyboardFocus (true) && nameBox.getText() != proc.state->name) nameBox.setText (proc.state->name, false);   // host track adı geldiyse

    const double t = timeline.shownTime();
    const int m = (int) (t / 60.0);
    timeLabel.setText (juce::String (m) + ":" + juce::String::formatted ("%06.3f", t - m * 60.0), juce::dontSendNotification);

    const bool pl = timeline.isPlayingNow();
    if (pl != wasPlaying) { wasPlaying = pl; playBtn.icon = pl ? Icon::stop() : Icon::play(); playBtn.repaint(); }

    const auto now = juce::Time::getMillisecondCounter();
    auto s = timeline.jobText();
    const bool busy = timeline.busy();
    if (s.isEmpty() && now < toastUntil) s = toastText;
    status.setColour (juce::Label::textColourId, busy ? Pal::accent.brighter (0.3f) : Pal::warn);
    status.setText (s, juce::dontSendNotification);
    scanBtn.setButtonText (busy ? TR ("Durdur") : TR ("Tara"));
    syncBtn.setButtonText (TR ("Senkron ") + juce::String (juce::roundToInt (Settings::get().syncMs.load())) + " ms");
}

void MadenciEditor::paint (juce::Graphics& g)
{
    g.fillAll (Pal::bg);

    g.setColour (Pal::panel);
    g.fillRect (barR);
    g.setColour (Pal::line);
    g.drawHorizontalLine (barR.getBottom() - 1, 0.f, (float) getWidth());

    // logo: yuvarlatılmış kare + "M" dağ silüeti
    const auto lg = juce::Rectangle<float> (16.f, 15.f, 30.f, 30.f);
    g.setGradientFill (juce::ColourGradient (Pal::accent.brighter (0.35f), lg.getX(), lg.getY(), Pal::accent.darker (0.35f), lg.getRight(), lg.getBottom(), false));
    g.fillRoundedRectangle (lg, 9.f);
    juce::Path m;
    m.startNewSubPath (23.f, 37.f); m.lineTo (23.f, 24.f); m.lineTo (31.f, 32.f); m.lineTo (39.f, 24.f); m.lineTo (39.f, 37.f);
    g.setColour (juce::Colours::white);
    g.strokePath (m, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setFont (uiFont (14.f, true).withExtraKerningFactor (0.2f));
    g.drawText ("MADENCI", 56, 16, 100, 28, juce::Justification::centredLeft, false);

}

void MadenciEditor::resized()
{
    auto a = getLocalBounds();
    barR = a.removeFromTop (56);
    auto top = barR.reduced (16, 11);
    top.removeFromLeft (150);
    nameBox.setBounds (top.removeFromLeft (140));
    top.removeFromLeft (24);
    prevBtn.setBounds (top.removeFromLeft (34));
    top.removeFromLeft (4);
    playBtn.setBounds (top.removeFromLeft (38));
    top.removeFromLeft (4);
    loopBtn.setBounds (top.removeFromLeft (34));
    top.removeFromLeft (12);
    timeLabel.setBounds (top.removeFromLeft (100));

    seekBox.setBounds (top.removeFromRight (200));
    top.removeFromRight (8);
    syncBtn.setBounds (top.removeFromRight (118));
    top.removeFromRight (8);
    scanBtn.setBounds (top.removeFromRight (70));

    status.setBounds (566, 11, juce::jmax (0, getWidth() - 566 - 16 - 200 - 8 - 118 - 8 - 70 - 8), 34);

    timeline.setBounds (a);
    panel.setArea (a);
}
