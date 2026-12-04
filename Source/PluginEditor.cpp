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

    autoBtn.setButtonText (TR ("Otomatik hazırla"));
    autoBtn.setTooltip (TR ("Efekt eklenince / değişince kaynak sesi MMC ile kendiliğinden tarar"));
    autoBtn.setToggleState (Settings::get().autoPrime.load(), juce::dontSendNotification);
    autoBtn.onClick = [this] { Settings::get().autoPrime = autoBtn.getToggleState(); Settings::get().save(); };
    addAndMakeVisible (autoBtn);

    scanBtn.setButtonText (TR ("Tara"));
    scanBtn.setTooltip (TR ("Görünen aralığı baştan sona oynatıp tüm vokalin waveform'unu önceden çıkarır"));
    scanBtn.getProperties().set ("primary", true);
    scanBtn.onClick = [this] { if (timeline.busy()) timeline.cancelJob(); else timeline.scanView(); };
    addAndMakeVisible (scanBtn);

    syncBtn.setTooltip (TR ("İmleç / ses senkronu"));
    syncBtn.onClick = [this] { openSync(); };
    addAndMakeVisible (syncBtn);

    // inspector
    for (auto* s : { &s1, &s2 })
    {
        s->setSliderStyle (juce::Slider::LinearHorizontal);
        s->setTextBoxStyle (juce::Slider::TextBoxRight, false, 62, 22);
        addChildComponent (s);
    }
    s1.onValueChange = [this] { applyParam (0, (float) s1.getValue()); };
    s2.onValueChange = [this] { applyParam (1, (float) s2.getValue()); };

    for (auto* l : { &l1, &l2, &info, &selLabel, &status, &timeLabel }) addAndMakeVisible (l);
    selLabel.setFont (uiFont (15.f, true));
    status.setJustificationType (juce::Justification::centredRight);
    status.setFont (uiFont (12.f));
    for (auto* l : { &l1, &l2 }) { l->setColour (juce::Label::textColourId, Pal::dim); l->setFont (uiFont (12.5f)); }
    info.setColour (juce::Label::textColourId, Pal::dim);
    info.setFont (uiFont (12.5f));

    for (int i = 0; i < kNumNotes; ++i) notes.items.add (noteDef (i).name);
    notes.onPick = [this] (int d)
    {
        std::shared_ptr<TrackState> t; Effect e;
        if (timeline.getSelected (t, e)) timeline.modify (t, e.id, [d] (Effect& f) { f.div = d; });
    };
    addChildComponent (notes);

    primeBtn.setButtonText (TR ("Şimdi tara"));
    primeBtn.setTooltip (TR ("Bu efektin kaynağını host'u oynatarak yakalar (zaten varsa yeniden)"));
    primeBtn.onClick = [this] { timeline.primeSelected(); };
    addChildComponent (primeBtn);

    delBtn.icon = Icon::trash();    delBtn.setTooltip (TR ("Sil (Delete)"));
    dupBtn.icon = Icon::copy();     dupBtn.setTooltip (TR ("Çoğalt"));
    listenBtn.icon = Icon::play();  listenBtn.setTooltip (TR ("Efekti dinle (çift tık)"));
    delBtn.onClick = [this] { timeline.deleteSelected(); };
    dupBtn.onClick = [this] { timeline.duplicateSelected(); };
    listenBtn.onClick = [this] { timeline.audition(); };
    for (auto* b : { &delBtn, &dupBtn, &listenBtn }) addChildComponent (b);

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

void MadenciEditor::applyParam (int idx, float v)
{
    std::shared_ptr<TrackState> t; Effect e;
    if (timeline.getSelected (t, e))
        timeline.modify (t, e.id, [idx, v] (Effect& f) { f.p[idx] = v; });
}

void MadenciEditor::refreshPanel()
{
    std::shared_ptr<TrackState> t; Effect e;
    const bool has = timeline.getSelected (t, e);
    for (juce::Component* c : { (juce::Component*) &l1, (juce::Component*) &l2, (juce::Component*) &s1, (juce::Component*) &s2,
                                (juce::Component*) &delBtn, (juce::Component*) &dupBtn, (juce::Component*) &listenBtn })
        c->setVisible (has);
    notes.setVisible (has && e.type == Stutter);
    primeBtn.setVisible (has && e.type != Thick);
    info.setVisible (has);

    if (! has)
    {
        accent = Pal::faint;
        selLabel.setText (TR ("Efekt seçili değil — timeline'a sağ tıkla → Efekt ekle"), juce::dontSendNotification);
        selLabel.setColour (juce::Label::textColourId, Pal::dim);
        selLabel.setFont (uiFont (13.f));
        repaint();
        return;
    }

    const auto& fi = fxInfo (e.type);
    accent = juce::Colour (fi.colour);
    selLabel.setFont (uiFont (15.f, true));
    selLabel.setColour (juce::Label::textColourId, Pal::text);
    selLabel.setText (TR (fi.name) + "   " + t->name, juce::dontSendNotification);
    l1.setText (TR (fi.p[0].name), juce::dontSendNotification);
    l2.setText (TR (fi.p[1].name), juce::dontSendNotification);
    for (auto* s : { &s1, &s2 }) s->setColour (juce::Slider::trackColourId, accent);
    s1.setRange (fi.p[0].mn, fi.p[0].mx, fi.p[0].step);
    s2.setRange (fi.p[1].mn, fi.p[1].mx, fi.p[1].step);
    s1.setNumDecimalPlacesToDisplay (fi.p[0].step >= 1.f ? 0 : 2);
    s1.setTextValueSuffix (e.type == Stutter ? TR (" ×") : e.type == Thick ? juce::String (" st") : juce::String());
    s1.setValue (e.p[0], juce::dontSendNotification);
    s2.setValue (e.p[1], juce::dontSendNotification);
    notes.col = accent;
    notes.sel = e.div;
    notes.repaint();
    repaint();
}

void MadenciEditor::timerCallback()
{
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

    std::shared_ptr<TrackState> ts; Effect e;
    if (! timeline.getSelected (ts, e)) return;
    const bool needs = e.type != Thick, ready = ! needs || ts->isReady (e.id);
    primeBtn.setVisible (needs && ! ready);
    const double host = ts->hostBpm.load();
    juce::String txt = ready ? TR ("● hazır") : TR ("○ kaynak henüz yakalanmadı");
    if (e.type == Stutter)
        txt = juce::String (effBpm (host), 1) + " BPM " + (host >= 20.0 ? TR ("(projeden)") : TR ("(proje BPM vermiyor)")) + "   " + txt;
    info.setText (txt, juce::dontSendNotification);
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

    // inspector kartı
    const auto c = cardR.toFloat();
    g.setColour (Pal::card);
    g.fillRoundedRectangle (c, 14.f);
    g.setColour (Pal::line);
    g.drawRoundedRectangle (c.reduced (0.5f), 14.f, 1.f);
    g.setColour (accent);
    g.fillEllipse (c.getX() + 20.f, c.getY() + 26.f, 8.f, 8.f);
}

void MadenciEditor::resized()
{
    auto a = getLocalBounds();
    barR = a.removeFromTop (60);
    auto top = barR.reduced (16, 13);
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
    top.removeFromRight (14);
    autoBtn.setBounds (top.removeFromRight (140));
    top.removeFromRight (8);
    scanBtn.setBounds (top.removeFromRight (70));

    auto bottom = a.removeFromBottom (172);
    cardR = bottom.reduced (14, 10);
    auto in = cardR.reduced (20, 14);

    auto row0 = in.removeFromTop (30);
    row0.removeFromLeft (20);   // renk noktası
    delBtn.setBounds (row0.removeFromRight (30));
    row0.removeFromRight (4);
    dupBtn.setBounds (row0.removeFromRight (30));
    row0.removeFromRight (4);
    listenBtn.setBounds (row0.removeFromRight (30));
    status.setBounds (row0.removeFromRight (juce::jmin (380, row0.getWidth() / 2)));
    selLabel.setBounds (row0);

    in.removeFromTop (8);
    auto left = in.removeFromLeft (in.getWidth() / 2);
    auto r1 = left.removeFromTop (38), r2 = left.removeFromTop (38);
    l1.setBounds (r1.removeFromLeft (76)); s1.setBounds (r1);
    l2.setBounds (r2.removeFromLeft (76)); s2.setBounds (r2);

    in.removeFromLeft (28);
    notes.setBounds (in.removeFromTop (32).withTrimmedRight (4));
    in.removeFromTop (6);
    auto r3 = in.removeFromTop (30);
    primeBtn.setBounds (r3.removeFromRight (96).reduced (0, 2));
    info.setBounds (r3);

    timeline.setBounds (a);
}
