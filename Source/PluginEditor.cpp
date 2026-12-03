#include "PluginEditor.h"

MadenciEditor::MadenciEditor (MadenciProcessor& p)
    : AudioProcessorEditor (&p), proc (p), timeline (p.state)
{
    setLookAndFeel (&look);
    HostSeek::get().restoreLast();   // son seçilen MIDI çıkışı yeni instance'ta da açık gelsin
    addAndMakeVisible (timeline);

    nameBox.setText (proc.state->name, false);
    nameBox.setIndents (10, 6);
    nameBox.onTextChange = [this] { proc.state->name = nameBox.getText(); };
    addAndMakeVisible (nameBox);

    // host konum atlaması (MMC Locate) için MIDI çıkışı
    seekBox.addItem (TR ("Atlama: kapalı"), 1);
    int id = 2;
    for (auto& d : HostSeek::get().devices()) seekBox.addItem (TR ("Atlama → ") + d, id++);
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
        const auto name = seekBox.getItemText (i).fromFirstOccurrenceOf (TR ("Atlama → "), false, false);
        if (! HostSeek::get().open (name)) { showToast (TR ("Çıkış açılamadı.")); seekBox.setSelectedId (1, juce::dontSendNotification); }
    };
    addAndMakeVisible (seekBox);

    for (auto* s : { &s1, &s2 })
    {
        s->setSliderStyle (juce::Slider::LinearHorizontal);
        s->setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 22);
        addChildComponent (s);
    }
    s1.onValueChange = [this] { applyParam (0, (float) s1.getValue()); };
    s2.onValueChange = [this] { applyParam (1, (float) s2.getValue()); };

    for (auto* l : { &selLabel, &toast, &l1, &l2, &l3 }) addChildComponent (l);
    selLabel.setFont (juce::FontOptions (15.f, juce::Font::bold));
    selLabel.setVisible (true);
    toast.setJustificationType (juce::Justification::centredRight);
    toast.setColour (juce::Label::textColourId, juce::Colour (0xffffc857));
    toast.setFont (12.f);
    for (auto* l : { &l1, &l2, &l3 }) { l->setColour (juce::Label::textColourId, Pal::dim); l->setFont (13.f); }

    addChildComponent (delBtn);
    delBtn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff3a1f27));
    dupBtn.setButtonText (TR ("Çoğalt"));
    addChildComponent (dupBtn);

    // Stutter: nota değeri + BPM kaynağı
    l3.setText (TR ("Nota"), juce::dontSendNotification);
    divBox.addItem ("1/4", 1); divBox.addItem ("1/8", 2); divBox.addItem ("1/16", 3);
    divBox.onChange = [this]
    {
        std::shared_ptr<TrackState> t; Effect e;
        const int d = divBox.getSelectedId() - 1;
        if (d >= 0 && timeline.getSelected (t, e)) timeline.modify (t, e.id, [d] (Effect& f) { f.div = d; });
    };
    autoBtn.setButtonText (TR ("Projeden BPM"));
    autoBtn.onClick = [this]
    {
        std::shared_ptr<TrackState> t; Effect e;
        const bool on = autoBtn.getToggleState();
        if (timeline.getSelected (t, e)) { timeline.modify (t, e.id, [on] (Effect& f) { f.autoBpm = on; }); refreshPanel(); }
    };
    addChildComponent (divBox);
    addChildComponent (autoBtn);

    // Reverse reverb kaynağı henüz duyulmadıysa host'u MMC ile oynatıp önbelleğe alır
    primeBtn.setButtonText (TR ("Kaynağı dinle"));
    primeBtn.onClick = [this]
    {
        std::shared_ptr<TrackState> t; Effect e;
        if (timeline.getSelected (t, e)) timeline.prime (e.start, e.length);
    };
    addChildComponent (primeBtn);
    delBtn.onClick = [this] { timeline.deleteSelected(); };
    dupBtn.onClick = [this] { timeline.duplicateSelected(); };

    timeline.onSelectionChanged = [this] { refreshPanel(); };
    timeline.onNoSeekOutput = [this]
    {
        showToast (TR ("Atlamak için sağ üstten MIDI çıkışı seç (loopMIDI + Studio One MMC)."));
    };
    refreshPanel();
    startTimerHz (4);

    setSize (1000, 580);
    setResizable (true, true);
    setResizeLimits (780, 440, 2400, 1400);
}

MadenciEditor::~MadenciEditor() { stopTimer(); setLookAndFeel (nullptr); }

void MadenciEditor::showToast (const juce::String& m)
{
    toast.setText (m, juce::dontSendNotification);
    toast.setVisible (true);
    juce::Component::SafePointer<MadenciEditor> safe (this);
    juce::Timer::callAfterDelay (6000, [safe] { if (safe != nullptr) safe->toast.setVisible (false); });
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
    for (juce::Component* c : { (juce::Component*) &l1, (juce::Component*) &l2, (juce::Component*) &s1,
                                (juce::Component*) &s2, (juce::Component*) &delBtn, (juce::Component*) &dupBtn })
        c->setVisible (has);
    const bool stut = has && e.type == Stutter;
    for (juce::Component* c : { (juce::Component*) &l3, (juce::Component*) &divBox, (juce::Component*) &autoBtn })
        c->setVisible (stut);
    primeBtn.setVisible (has && e.type == ReverseReverb && ! t->isReady (e.id));

    if (! has)
    {
        accent = Pal::stroke;
        selLabel.setText (TR ("Efekt seçili değil — timeline'da sağ tıkla → Efekt ekle."), juce::dontSendNotification);
        selLabel.setColour (juce::Label::textColourId, Pal::dim);
        repaint();
        return;
    }

    const auto& fi = fxInfo (e.type);
    accent = juce::Colour (fi.colour);
    selLabel.setColour (juce::Label::textColourId, Pal::text);
    selLabel.setText (TR (fi.name) + "  ·  " + t->name, juce::dontSendNotification);
    l1.setText (TR (fi.p[0].name), juce::dontSendNotification);
    l2.setText (TR (fi.p[1].name), juce::dontSendNotification);
    for (auto* s : { &s1, &s2 }) s->setColour (juce::Slider::trackColourId, accent);
    s1.setRange (fi.p[0].mn, fi.p[0].mx, fi.p[0].mx - fi.p[0].mn > 100.f ? 0.1 : 0.01);
    s2.setRange (fi.p[1].mn, fi.p[1].mx, 0.01);
    s1.setValue (e.p[0], juce::dontSendNotification);
    s2.setValue (e.p[1], juce::dontSendNotification);
    if (stut)
    {
        divBox.setSelectedId (e.div + 1, juce::dontSendNotification);
        autoBtn.setToggleState (e.autoBpm, juce::dontSendNotification);
        s1.setEnabled (! e.autoBpm);
        if (e.autoBpm && t->hostBpm > 0.0) s1.setValue (t->hostBpm, juce::dontSendNotification);
    }
    else s1.setEnabled (true);
    repaint();
}

void MadenciEditor::timerCallback()   // host BPM'i ve "kaynak hazır" durumu kendiliğinden değişir
{
    std::shared_ptr<TrackState> t; Effect e;
    if (! timeline.getSelected (t, e)) return;
    if (e.type == Stutter && e.autoBpm && t->hostBpm > 0.0) s1.setValue (t->hostBpm, juce::dontSendNotification);
    if (e.type == ReverseReverb) primeBtn.setVisible (! t->isReady (e.id));
}

void MadenciEditor::paint (juce::Graphics& g)
{
    g.fillAll (Pal::bg);

    g.setGradientFill (juce::ColourGradient (Pal::panel.brighter (0.05f), 0.f, 0.f, Pal::panel, 0.f, (float) headerR.getBottom(), false));
    g.fillRect (headerR);
    g.setColour (Pal::stroke);
    g.drawHorizontalLine (headerR.getBottom() - 1, 0.f, (float) getWidth());

    // logo
    const auto lg = juce::Rectangle<float> (16.f, 12.f, 28.f, 28.f);
    g.setGradientFill (juce::ColourGradient (Pal::accent.brighter (0.3f), lg.getX(), lg.getY(), Pal::accent.darker (0.3f), lg.getRight(), lg.getBottom(), false));
    g.fillRoundedRectangle (lg, 8.f);
    juce::Path m;   // "M" şeklinde madenci dağı
    m.startNewSubPath (22.f, 37.f); m.lineTo (22.f, 22.f); m.lineTo (30.f, 31.f); m.lineTo (38.f, 22.f); m.lineTo (38.f, 37.f);
    g.setColour (juce::Colours::white);
    g.strokePath (m, juce::PathStrokeType (2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setFont (juce::FontOptions (19.f, juce::Font::bold));
    g.drawText ("MADENCI", 54, 8, 120, 26, juce::Justification::centredLeft, false);
    g.setColour (Pal::dim);
    g.setFont (11.f);
    g.drawText (TR ("vokal efekt timeline'ı"), 54, 28, 130, 14, juce::Justification::centredLeft, false);

    // alt kart
    const auto c = cardR.toFloat();
    g.setColour (Pal::card);
    g.fillRoundedRectangle (c, 12.f);
    g.setColour (Pal::stroke);
    g.drawRoundedRectangle (c.reduced (0.5f), 12.f, 1.f);
    {
        juce::Graphics::ScopedSaveState ss (g);
        juce::Path clip; clip.addRoundedRectangle (c, 12.f);
        g.reduceClipRegion (clip);
        g.setColour (accent);
        g.fillRect (c.withWidth (4.f));
    }
}

void MadenciEditor::resized()
{
    auto a = getLocalBounds();
    headerR = a.removeFromTop (52);
    auto top = headerR.reduced (10, 10);
    top.removeFromLeft (180);
    nameBox.setBounds (top.removeFromLeft (170));
    seekBox.setBounds (top.removeFromRight (230));

    auto bottom = a.removeFromBottom (166);
    cardR = bottom.reduced (10, 8);
    auto bot = cardR.reduced (18, 10);
    bot.removeFromLeft (4);

    auto head = bot.removeFromTop (24);
    selLabel.setBounds (head.removeFromLeft (head.getWidth() / 2));
    toast.setBounds (head);

    auto btns = bot.removeFromRight (110);
    delBtn.setBounds (btns.removeFromTop (30));
    btns.removeFromTop (8);
    dupBtn.setBounds (btns.removeFromTop (30));
    bot.removeFromRight (16);
    bot.removeFromTop (4);
    auto r1 = bot.removeFromTop (32), r2 = bot.removeFromTop (32), r3 = bot.removeFromTop (32);
    l1.setBounds (r1.removeFromLeft (100)); s1.setBounds (r1);
    l2.setBounds (r2.removeFromLeft (100)); s2.setBounds (r2);
    const auto pr = r3.removeFromLeft (170);   // stutter'da "Projeden BPM", reverse reverb'de "Kaynağı dinle" (ikisi aynı anda görünmez)
    autoBtn.setBounds (pr);
    primeBtn.setBounds (pr.reduced (0, 2));
    r3.removeFromLeft (12);
    l3.setBounds (r3.removeFromLeft (50));
    divBox.setBounds (r3.removeFromLeft (90).reduced (0, 3));

    timeline.setBounds (a);
}
