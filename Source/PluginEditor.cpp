#include "PluginEditor.h"

MadenciEditor::MadenciEditor (MadenciProcessor& p)
    : AudioProcessorEditor (&p), proc (p), timeline (p.state)
{
    addAndMakeVisible (timeline);

    nameBox.setText (proc.state->name, false);
    nameBox.onTextChange = [this] { proc.state->name = nameBox.getText(); };
    addAndMakeVisible (nameBox);

    linkBtn.setButtonText (TR ("Tüm vokalleri düzenle"));
    linkBtn.onClick = [this] { timeline.setShowAll (linkBtn.getToggleState()); };
    addAndMakeVisible (linkBtn);

    for (auto* s : { &s1, &s2 })
    {
        s->setSliderStyle (juce::Slider::LinearHorizontal);
        s->setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 20);
        addChildComponent (s);
    }
    s1.onValueChange = [this] { applyParam (0, (float) s1.getValue()); };
    s2.onValueChange = [this] { applyParam (1, (float) s2.getValue()); };

    for (auto* l : { &selLabel, &l1, &l2 }) addChildComponent (l);
    selLabel.setVisible (true);
    addChildComponent (delBtn);
    dupBtn.setButtonText (TR ("Çoğalt"));
    addChildComponent (dupBtn);
    delBtn.onClick = [this] { timeline.deleteSelected(); };
    dupBtn.onClick = [this] { timeline.duplicateSelected(); };

    timeline.onSelectionChanged = [this] { refreshPanel(); };
    refreshPanel();

    setSize (1000, 560);
    setResizable (true, true);
    setResizeLimits (700, 400, 2400, 1400);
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

    if (! has) { selLabel.setText (TR ("Efekt seçili değil. Timeline'da sağ tıkla → Efekt ekle."), juce::dontSendNotification); return; }

    const auto& fi = fxInfo (e.type);
    selLabel.setText (TR (fi.name) + " — " + t->name, juce::dontSendNotification);
    l1.setText (TR (fi.p[0].name), juce::dontSendNotification);
    l2.setText (TR (fi.p[1].name), juce::dontSendNotification);
    s1.setRange (fi.p[0].mn, fi.p[0].mx, fi.p[0].mx - fi.p[0].mn > 100.f ? 1.0 : 0.01);
    s2.setRange (fi.p[1].mn, fi.p[1].mx, 0.01);
    s1.setValue (e.p[0], juce::dontSendNotification);
    s2.setValue (e.p[1], juce::dontSendNotification);
}

void MadenciEditor::paint (juce::Graphics& g) { g.fillAll (juce::Colour (0xff17171a)); }

void MadenciEditor::resized()
{
    auto a = getLocalBounds();
    auto top = a.removeFromTop (36).reduced (8, 5);
    nameBox.setBounds (top.removeFromLeft (180));
    top.removeFromLeft (12);
    linkBtn.setBounds (top.removeFromLeft (240));

    auto bot = a.removeFromBottom (92).reduced (10, 6);
    selLabel.setBounds (bot.removeFromTop (22));
    auto btns = bot.removeFromRight (110);
    delBtn.setBounds (btns.removeFromTop (28));
    btns.removeFromTop (6);
    dupBtn.setBounds (btns.removeFromTop (28));
    auto r1 = bot.removeFromTop (28), r2 = bot.removeFromTop (28);
    l1.setBounds (r1.removeFromLeft (100)); s1.setBounds (r1.reduced (0, 2));
    l2.setBounds (r2.removeFromLeft (100)); s2.setBounds (r2.reduced (0, 2));

    timeline.setBounds (a);
}
