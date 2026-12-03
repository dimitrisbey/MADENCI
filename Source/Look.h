#pragma once
#include "Shared.h"

namespace Pal
{
    inline const juce::Colour bg     { 0xff0f0f13 };
    inline const juce::Colour panel  { 0xff17171c };
    inline const juce::Colour card   { 0xff1d1d24 };
    inline const juce::Colour field  { 0xff26262f };
    inline const juce::Colour stroke { 0xff2e2e38 };
    inline const juce::Colour text   { 0xffeeeef4 };
    inline const juce::Colour dim    { 0xff8d8d9b };
    inline const juce::Colour accent { 0xff7c5cff };
    inline const juce::Colour wave   { 0xff5eb1ff };
    inline const juce::Colour head   { 0xffff5a5f };
}

struct MadenciLook : juce::LookAndFeel_V4
{
    MadenciLook()
    {
        using namespace juce;
        setColour (ResizableWindow::backgroundColourId, Pal::bg);
        setColour (Label::textColourId, Pal::text);
        setColour (Slider::textBoxTextColourId, Pal::text);
        setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
        setColour (Slider::textBoxBackgroundColourId, Pal::field);
        setColour (Slider::trackColourId, Pal::accent);
        setColour (TextButton::buttonColourId, Pal::field);
        setColour (TextButton::textColourOffId, Pal::text);
        setColour (ComboBox::backgroundColourId, Pal::field);
        setColour (ComboBox::outlineColourId, Pal::stroke);
        setColour (ComboBox::textColourId, Pal::text);
        setColour (ComboBox::arrowColourId, Pal::dim);
        setColour (TextEditor::backgroundColourId, Pal::field);
        setColour (TextEditor::textColourId, Pal::text);
        setColour (TextEditor::outlineColourId, Pal::stroke);
        setColour (TextEditor::focusedOutlineColourId, Pal::accent);
        setColour (TextEditor::highlightColourId, Pal::accent.withAlpha (0.4f));
        setColour (CaretComponent::caretColourId, Pal::text);
        setColour (PopupMenu::backgroundColourId, Pal::card);
        setColour (PopupMenu::textColourId, Pal::text);
        setColour (PopupMenu::headerTextColourId, Pal::dim);
        setColour (PopupMenu::highlightedBackgroundColourId, Pal::accent.withAlpha (0.35f));
        setColour (PopupMenu::highlightedTextColourId, Colours::white);
    }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                           juce::Slider::SliderStyle, juce::Slider& s) override
    {
        const float cy = (float) y + (float) h * 0.5f, th = 4.f, r = 7.f;
        juce::Rectangle<float> track ((float) x + r, cy - th * 0.5f, (float) w - 2.f * r, th);
        const auto col = s.findColour (juce::Slider::trackColourId);
        pos = juce::jlimit (track.getX(), track.getRight(), pos);

        g.setColour (Pal::field.brighter (0.15f));
        g.fillRoundedRectangle (track, th * 0.5f);
        g.setColour (col);
        g.fillRoundedRectangle (track.withRight (pos), th * 0.5f);
        if (s.isMouseOverOrDragging())
        {
            g.setColour (col.withAlpha (0.25f));
            g.fillEllipse (pos - r - 4.f, cy - r - 4.f, 2.f * (r + 4.f), 2.f * (r + 4.f));
        }
        g.setColour (juce::Colours::white);
        g.fillEllipse (pos - r + 1.f, cy - r + 1.f, 2.f * r - 2.f, 2.f * r - 2.f);
        g.setColour (col);
        g.drawEllipse (pos - r + 1.f, cy - r + 1.f, 2.f * r - 2.f, 2.f * r - 2.f, 2.f);
    }

    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool over, bool) override
    {
        auto r = b.getLocalBounds().toFloat();
        const float sw = 34.f, sh = 18.f;
        juce::Rectangle<float> pill (r.getX(), r.getCentreY() - sh * 0.5f, sw, sh);
        const bool on = b.getToggleState();
        g.setColour (on ? Pal::accent : Pal::field.brighter (0.2f));
        g.fillRoundedRectangle (pill, sh * 0.5f);
        g.setColour (juce::Colours::white);
        g.fillEllipse (on ? pill.getRight() - sh + 2.f : pill.getX() + 2.f, pill.getY() + 2.f, sh - 4.f, sh - 4.f);
        g.setColour (over || on ? Pal::text : Pal::dim);
        g.setFont (13.f);
        g.drawText (b.getButtonText(), r.withTrimmedLeft (sw + 9.f).toNearestInt(), juce::Justification::centredLeft, true);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& c, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (down ? c.brighter (0.18f) : over ? c.brighter (0.09f) : c);
        g.fillRoundedRectangle (r, 7.f);
        g.setColour (Pal::stroke);
        g.drawRoundedRectangle (r, 7.f, 1.f);
    }

    void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& cb) override
    {
        auto r = juce::Rectangle<float> (0.f, 0.f, (float) w, (float) h).reduced (0.5f);
        g.setColour (cb.findColour (juce::ComboBox::backgroundColourId));
        g.fillRoundedRectangle (r, 7.f);
        g.setColour (cb.findColour (juce::ComboBox::outlineColourId));
        g.drawRoundedRectangle (r, 7.f, 1.f);
        juce::Path p;
        const float ax = (float) w - 15.f, ay = (float) h * 0.5f;
        p.addTriangle (ax - 4.f, ay - 2.f, ax + 4.f, ay - 2.f, ax, ay + 3.f);
        g.setColour (cb.findColour (juce::ComboBox::arrowColourId));
        g.fillPath (p);
    }

    void fillTextEditorBackground (juce::Graphics& g, int w, int h, juce::TextEditor& t) override
    {
        g.setColour (t.findColour (juce::TextEditor::backgroundColourId));
        g.fillRoundedRectangle (0.f, 0.f, (float) w, (float) h, 7.f);
    }

    void drawTextEditorOutline (juce::Graphics& g, int w, int h, juce::TextEditor& t) override
    {
        g.setColour (t.findColour (t.hasKeyboardFocus (true) ? juce::TextEditor::focusedOutlineColourId
                                                              : juce::TextEditor::outlineColourId));
        g.drawRoundedRectangle (0.5f, 0.5f, (float) w - 1.f, (float) h - 1.f, 7.f, 1.f);
    }
};
