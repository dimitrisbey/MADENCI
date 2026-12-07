#pragma once
#include "Shared.h"
#include "History.h"

namespace Pal
{
    inline const juce::Colour bg     { 0xff151517 };
    inline const juce::Colour panel  { 0xff1f1f21 };
    inline const juce::Colour lane   { 0xff18181a };
    inline const juce::Colour card   { 0xff2a2a2d };
    inline const juce::Colour field  { 0xff353538 };
    inline const juce::Colour line   { 0xff343437 };
    inline const juce::Colour text   { 0xfff5f5f7 };
    inline const juce::Colour dim    { 0xff98989f };
    inline const juce::Colour faint  { 0xff5a5a5f };
    inline const juce::Colour accent { 0xff0a84ff };
    inline const juce::Colour wave   { 0xff64d2ff };
    inline const juce::Colour head   { 0xffff453a };
    inline const juce::Colour warn   { 0xffffd60a };
    inline const juce::Colour ok     { 0xff32d74b };
}

// Efekt gradyanı: ana renkten, tonu hafif kaydırılmış ikinci renge
inline juce::Colour fxC1 (int t) { return juce::Colour (fxInfo (t).colour).brighter (0.12f); }
inline juce::Colour fxC2 (int t) { return juce::Colour (fxInfo (t).colour).withRotatedHue (0.09f).darker (0.12f); }

inline juce::Font uiFont (float h, bool bold = false) { return juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain)); }
inline juce::Font monoFont (float h) { return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), h, juce::Font::plain)); }

// 0..1 kareye çizilmiş, doldurulabilir ikonlar
namespace Icon
{
    inline juce::Path stroked (const juce::Path& p, float w)
    {
        juce::Path o;
        juce::PathStrokeType (w, juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createStrokedPath (o, p);
        return o;
    }
    inline juce::Path play()  { juce::Path p; p.addTriangle (.30f, .16f, .30f, .84f, .86f, .50f); return p; }
    inline juce::Path plus()  { juce::Path p; p.addRoundedRectangle (.43f, .18f, .14f, .64f, .05f); p.addRoundedRectangle (.18f, .43f, .64f, .14f, .05f); return p; }
    inline juce::Path stop()  { juce::Path p; p.addRoundedRectangle (.22f, .22f, .56f, .56f, .09f); return p; }
    inline juce::Path prev()  { juce::Path p; p.addRoundedRectangle (.16f, .18f, .11f, .64f, .04f); p.addTriangle (.84f, .18f, .84f, .82f, .32f, .50f); return p; }
    inline juce::Path undo()   // sola dönen ok (geri al)
    {
        juce::Path q; q.addCentredArc (.5f, .58f, .27f, .27f, 0.f, -1.5708f, 2.2f, true);
        auto p = stroked (q, .10f);
        p.addTriangle (.06f, .56f, .40f, .56f, .23f, .84f);
        return p;
    }
    inline juce::Path redo() { auto p = undo(); p.applyTransform (juce::AffineTransform::scale (-1.f, 1.f).translated (1.f, 0.f)); return p; }
    inline juce::Path loop()
    {
        juce::Path q; q.addRoundedRectangle (.16f, .30f, .68f, .42f, .21f);
        auto p = stroked (q, .10f);
        p.addTriangle (.52f, .12f, .52f, .48f, .80f, .30f);
        return p;
    }
    inline juce::Path scan()
    {
        juce::Path p;
        const float h[] = { .30f, .62f, .86f, .50f, .24f };
        for (int i = 0; i < 5; ++i) p.addRoundedRectangle (.14f + .14f * (float) i, .5f - h[i] * .5f, .09f, h[i], .045f);
        return p;
    }
    inline juce::Path copy()
    {
        juce::Path a, b; a.addRoundedRectangle (.34f, .14f, .46f, .50f, .08f); b.addRoundedRectangle (.18f, .34f, .46f, .50f, .08f);
        auto p = stroked (a, .08f); p.addPath (stroked (b, .08f));
        return p;
    }
    inline juce::Path trash()
    {
        juce::Path p; p.addRoundedRectangle (.18f, .24f, .64f, .07f, .03f); p.addRoundedRectangle (.40f, .14f, .20f, .08f, .03f);
        juce::Path body; body.startNewSubPath (.26f, .36f); body.lineTo (.31f, .84f); body.lineTo (.69f, .84f); body.lineTo (.74f, .36f);
        p.addPath (stroked (body, .09f));
        return p;
    }
    inline juce::Path swell()
    {
        juce::Path p; const float h[] = { .18f, .30f, .46f, .64f, .86f };
        for (int i = 0; i < 5; ++i) p.addRoundedRectangle (.12f + .16f * (float) i, .5f - h[i] * .5f, .10f, h[i], .05f);
        return p;
    }
    inline juce::Path repeat()
    {
        juce::Path p;
        for (int i = 0; i < 4; ++i) p.addRoundedRectangle (.14f + .20f * (float) i, .24f, .12f, .52f, .06f);
        return p;
    }
    inline juce::Path layers()
    {
        juce::Path p;
        for (float cy : { .34f, .66f })
        {
            juce::Path w;
            for (int i = 0; i <= 24; ++i)
            {
                const float x = .10f + .80f * (float) i / 24.f, y = cy + .13f * std::sin ((float) i / 24.f * 9.4248f);
                if (i == 0) w.startNewSubPath (x, y); else w.lineTo (x, y);
            }
            p.addPath (stroked (w, .09f));
        }
        return p;
    }
    inline juce::Path room()      // yayılan halkalar (reverb odası)
    {
        juce::Path p;
        for (float r : { .14f, .28f, .42f })
        {
            juce::Path a; a.addCentredArc (.26f, .5f, r, r, 0.f, 0.6f, 2.54f, true);
            p.addPath (stroked (a, .08f));
        }
        p.addEllipse (.18f, .42f, .16f, .16f);
        return p;
    }
    inline juce::Path speaker()   // seviye
    {
        juce::Path p;
        p.startNewSubPath (.12f, .38f); p.lineTo (.28f, .38f); p.lineTo (.50f, .20f); p.lineTo (.50f, .80f); p.lineTo (.28f, .62f); p.lineTo (.12f, .62f); p.closeSubPath();
        for (float r : { .18f, .32f })
        {
            juce::Path a; a.addCentredArc (.50f, .5f, r, r, 0.f, 0.8f, 2.34f, true);
            p.addPath (stroked (a, .08f));
        }
        return p;
    }
    inline juce::Path pitch()     // yukarı / aşağı oklar
    {
        juce::Path p;
        p.addTriangle (.28f, .14f, .08f, .48f, .48f, .48f);
        p.addTriangle (.72f, .86f, .52f, .52f, .92f, .52f);
        return p;
    }
    inline juce::Path clock();
    inline juce::Path reel()      // makara (Tape Stop)
    {
        juce::Path c, p; c.addEllipse (.14f, .14f, .72f, .72f);
        p = stroked (c, .09f);
        p.addEllipse (.42f, .42f, .16f, .16f);
        for (int k = 0; k < 3; ++k)
        {
            juce::Path h; h.addEllipse (.455f, .22f, .09f, .09f);
            h.applyTransform (juce::AffineTransform::rotation ((float) k * juce::MathConstants<float>::twoPi / 3.f, .5f, .5f));
            p.addPath (h);
        }
        return p;
    }
    inline juce::Path fan()       // pervane (Fan)
    {
        juce::Path p;
        for (int k = 0; k < 3; ++k)
        {
            juce::Path b; b.addEllipse (.37f, .08f, .26f, .36f);
            b.applyTransform (juce::AffineTransform::rotation ((float) k * juce::MathConstants<float>::twoPi / 3.f, .5f, .5f));
            p.addPath (b);
        }
        p.addEllipse (.43f, .43f, .14f, .14f);
        return p;
    }
    inline juce::Path delay()     // küçülen yankı çubukları
    {
        juce::Path p; const float h[] = { .80f, .58f, .38f, .20f };
        for (int i = 0; i < 4; ++i) p.addRoundedRectangle (.12f + .20f * (float) i, .5f - h[i] * .5f, .12f, h[i], .06f);
        return p;
    }
    inline juce::Path phone()     // ahize
    {
        juce::Path a; a.startNewSubPath (.18f, .38f); a.quadraticTo (.5f, .86f, .82f, .38f);
        auto p = stroked (a, .14f);
        p.addRoundedRectangle (.08f, .16f, .24f, .28f, .07f);
        p.addRoundedRectangle (.68f, .16f, .24f, .28f, .07f);
        return p;
    }
    inline juce::Path wider()     // iki yana açılan oklar + orta çizgi
    {
        juce::Path p;
        p.addTriangle (.04f, .50f, .30f, .28f, .30f, .72f); p.addTriangle (.96f, .50f, .70f, .28f, .70f, .72f);
        p.addRoundedRectangle (.44f, .20f, .12f, .60f, .05f);
        juce::Path a; a.startNewSubPath (.34f, .50f); a.lineTo (.40f, .50f); juce::Path b; b.startNewSubPath (.60f, .50f); b.lineTo (.66f, .50f);
        p.addPath (stroked (a, .08f)); p.addPath (stroked (b, .08f));
        return p;
    }
    inline juce::Path flame()     // alev
    {
        juce::Path p;
        p.startNewSubPath (.50f, .06f);
        p.cubicTo (.62f, .26f, .84f, .38f, .80f, .64f);
        p.cubicTo (.78f, .84f, .64f, .94f, .50f, .94f);
        p.cubicTo (.34f, .94f, .20f, .82f, .20f, .64f);
        p.cubicTo (.20f, .50f, .30f, .42f, .36f, .32f);
        p.cubicTo (.40f, .42f, .44f, .44f, .46f, .44f);
        p.cubicTo (.50f, .34f, .46f, .20f, .50f, .06f);
        p.closeSubPath();
        return p;
    }
    inline juce::Path bars()      // vocoder bantları: farklı yükseklikte çubuklar
    {
        juce::Path p; const float h[] = { .30f, .62f, .86f, .50f, .72f, .38f };
        for (int i = 0; i < 6; ++i) p.addRoundedRectangle (.08f + .15f * (float) i, .5f - h[i] * .5f, .09f, h[i], .04f);
        return p;
    }
    inline juce::Path crowd()     // kalabalık: üç kafa
    {
        juce::Path p;
        p.addEllipse (.37f, .14f, .26f, .26f); p.addRoundedRectangle (.28f, .44f, .44f, .40f, .14f);
        p.addEllipse (.06f, .30f, .20f, .20f); p.addRoundedRectangle (.02f, .54f, .30f, .30f, .10f);
        p.addEllipse (.74f, .30f, .20f, .20f); p.addRoundedRectangle (.68f, .54f, .30f, .30f, .10f);
        return p;
    }
    inline juce::Path pan()       // sol / sağ oklar
    {
        juce::Path p;
        p.addTriangle (.06f, .50f, .38f, .26f, .38f, .74f);
        p.addTriangle (.94f, .50f, .62f, .26f, .62f, .74f);
        p.addEllipse (.44f, .44f, .12f, .12f);
        return p;
    }
    inline juce::Path drop()      // damla (Dry/Wet)
    {
        juce::Path p;
        p.startNewSubPath (.5f, .10f);
        p.cubicTo (.5f, .10f, .84f, .50f, .84f, .64f);
        p.cubicTo (.84f, .82f, .68f, .92f, .5f, .92f);
        p.cubicTo (.32f, .92f, .16f, .82f, .16f, .64f);
        p.cubicTo (.16f, .50f, .5f, .10f, .5f, .10f);
        p.closeSubPath();
        return p;
    }
    inline juce::Path palette()   // boya paleti (delikli)
    {
        juce::Path p; p.setUsingNonZeroWinding (false);
        p.addEllipse (.08f, .12f, .84f, .76f);
        const float d[][2] = { { .28f, .40f }, { .44f, .26f }, { .62f, .28f }, { .72f, .46f }, { .62f, .66f } };
        for (auto& c : d) p.addEllipse (c[0] - .06f, c[1] - .06f, .12f, .12f);
        return p;
    }
    inline juce::Path fullscreen (bool exit)   // tam ekran: köşe ayraçları dışa (gir) / içe (çık) bakar
    {
        juce::Path p;
        const float s = exit ? -1.f : 1.f, o = exit ? .38f : .16f;
        for (int k = 0; k < 4; ++k)
        {
            const float sx = k & 1 ? -1.f : 1.f, sy = k & 2 ? -1.f : 1.f;
            const float vx = k & 1 ? 1.f - o : o, vy = k & 2 ? 1.f - o : o;
            juce::Path q; q.startNewSubPath (vx + sx * s * .26f, vy); q.lineTo (vx, vy); q.lineTo (vx, vy + sy * s * .26f);
            p.addPath (stroked (q, .10f));
        }
        return p;
    }
    inline juce::Path forParam (const juce::String& n)
    {
        if (n.startsWith ("Dry")) return drop();
        if (n.startsWith ("Ping")) return pan();
        if (n.startsWith ("Mod")) return room();
        if (n.startsWith (TR ("Yumuşat"))) return clock();
        if (n.startsWith ("Oda")) return room();
        if (n.startsWith ("Tekrar")) return repeat();
        if (n.startsWith ("Pitch")) return pitch();
        if (n.startsWith (TR ("Başlangıç")) || n.startsWith (TR ("Bitiş"))) return clock();
        if (n.startsWith ("Derinlik")) return swell();
        if (n.startsWith ("Kuyruk")) return swell();
        if (n.startsWith ("Voices")) return layers();
        if (n.startsWith ("Depth")) return room();
        if (n.startsWith ("Random")) return repeat();
        if (n.startsWith ("Scale")) return pitch();
        if (n.startsWith (TR ("Genişlik"))) return pan();
        if (n.startsWith (TR ("Sıcaklık"))) return swell();
        if (n.startsWith ("Bant")) return layers();
        if (n.startsWith ("Reverb") || n.startsWith (TR ("Karanlık"))) return room();
        if (n.startsWith ("Pan")) return pan();
        return speaker();
    }
    inline juce::Path clock()
    {
        juce::Path c, h; c.addEllipse (.16f, .16f, .68f, .68f);
        h.startNewSubPath (.50f, .30f); h.lineTo (.50f, .52f); h.lineTo (.64f, .60f);
        auto p = stroked (c, .08f); p.addPath (stroked (h, .08f));
        return p;
    }
}

namespace Icon { inline juce::Path fx (int t) { return t == ReverseReverb ? swell() : t == Stutter ? repeat() : t == Thick ? layers() : t == TapeStop ? reel() : t == Delay ? delay() : t == Phone ? phone() : t == Harmony ? crowd() : t == Wider ? wider() : t == Burn ? flame() : t == Vocoder ? bars() : fan(); } }

struct IconButton : juce::Button
{
    juce::Path icon;
    IconButton() : juce::Button ({}) {}
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (1.f);
        const bool on = getToggleState();
        if (on || over || down)
        {
            g.setColour (on ? Pal::accent.withAlpha (0.22f) : Pal::text.withAlpha (down ? 0.13f : 0.07f));
            g.fillRoundedRectangle (r, 9.f);
        }
        g.setColour (! isEnabled() ? Pal::faint : on ? Pal::accent.brighter (0.45f) : Pal::text.withAlpha (over ? 1.f : 0.8f));
        g.fillPath (icon, icon.getTransformToScaleToFit (r.reduced (r.getWidth() * 0.22f), true));
    }
};

struct MadenciLook : juce::LookAndFeel_V4
{
    MadenciLook()
    {
        using namespace juce;
        setColour (ResizableWindow::backgroundColourId, Pal::bg);
        setColour (Label::textColourId, Pal::text);
        setColour (Slider::textBoxTextColourId, Pal::text);
        setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
        setColour (Slider::textBoxBackgroundColourId, Colours::transparentBlack);
        setColour (Slider::trackColourId, Pal::accent);
        setColour (TextButton::buttonColourId, Pal::field);
        setColour (TextButton::textColourOffId, Pal::text);
        setColour (TextButton::textColourOnId, Pal::text);
        setColour (ComboBox::backgroundColourId, Pal::field);
        setColour (ComboBox::outlineColourId, Pal::line);
        setColour (ComboBox::textColourId, Pal::text);
        setColour (ComboBox::arrowColourId, Pal::dim);
        setColour (TextEditor::backgroundColourId, Pal::field);
        setColour (TextEditor::textColourId, Pal::text);
        setColour (TextEditor::outlineColourId, Pal::line);
        setColour (TextEditor::focusedOutlineColourId, Pal::accent);
        setColour (TextEditor::highlightColourId, Pal::accent.withAlpha (0.4f));
        setColour (CaretComponent::caretColourId, Pal::text);
        setColour (PopupMenu::backgroundColourId, Pal::card);
        setColour (PopupMenu::textColourId, Pal::text);
        setColour (PopupMenu::headerTextColourId, Pal::dim);
        setColour (PopupMenu::highlightedBackgroundColourId, Pal::accent.withAlpha (0.35f));
        setColour (PopupMenu::highlightedTextColourId, Colours::white);
        setColour (TooltipWindow::backgroundColourId, Pal::card);
        setColour (TooltipWindow::textColourId, Pal::text);
        setColour (TooltipWindow::outlineColourId, Pal::line);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int) override { return uiFont (13.f, true); }
    juce::Font getComboBoxFont (juce::ComboBox&) override { return uiFont (13.f); }
    juce::Font getPopupMenuFont() override { return uiFont (13.f); }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                           juce::Slider::SliderStyle, juce::Slider& s) override
    {
        const float cy = (float) y + (float) h * 0.5f, th = 3.f, r = 6.f;
        juce::Rectangle<float> track ((float) x + r, cy - th * 0.5f, (float) w - 2.f * r, th);
        const auto col = s.isEnabled() ? s.findColour (juce::Slider::trackColourId) : Pal::faint;
        pos = juce::jlimit (track.getX(), track.getRight(), pos);

        g.setColour (Pal::line.brighter (0.25f));
        g.fillRoundedRectangle (track, th * 0.5f);
        g.setColour (col);
        g.fillRoundedRectangle (track.withRight (pos), th * 0.5f);
        if (s.isMouseOverOrDragging())
        {
            g.setColour (col.withAlpha (0.2f));
            g.fillEllipse (pos - r - 4.f, cy - r - 4.f, 2.f * (r + 4.f), 2.f * (r + 4.f));
        }
        g.setColour (juce::Colours::white);
        g.fillEllipse (pos - r, cy - r, 2.f * r, 2.f * r);
    }

    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool over, bool) override
    {
        auto r = b.getLocalBounds().toFloat();
        const float sw = 30.f, sh = 16.f;
        juce::Rectangle<float> pill (r.getX(), r.getCentreY() - sh * 0.5f, sw, sh);
        const bool on = b.getToggleState();
        g.setColour (on ? Pal::accent : Pal::line.brighter (0.3f));
        g.fillRoundedRectangle (pill, sh * 0.5f);
        g.setColour (juce::Colours::white);
        g.fillEllipse (on ? pill.getRight() - sh + 2.5f : pill.getX() + 2.5f, pill.getY() + 2.5f, sh - 5.f, sh - 5.f);
        g.setColour (over || on ? Pal::text : Pal::dim);
        g.setFont (uiFont (13.f));
        g.drawText (b.getButtonText(), r.withTrimmedLeft (sw + 8.f).toNearestInt(), juce::Justification::centredLeft, true);
    }

    // "primary" özelliği olan buton dolgulu (vurgu rengi), diğerleri hayalet
    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& c, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        if (b.getProperties()["primary"])
        {
            g.setColour (down ? Pal::accent.darker (0.15f) : over ? Pal::accent.brighter (0.12f) : Pal::accent);
            g.fillRoundedRectangle (r, 9.f);
            return;
        }
        g.setColour (down ? Pal::text.withAlpha (0.12f) : over ? Pal::text.withAlpha (0.07f) : juce::Colours::transparentBlack);
        g.fillRoundedRectangle (r, 9.f);
        g.setColour (Pal::line.brighter (0.15f));
        g.drawRoundedRectangle (r, 9.f, 1.f);
        juce::ignoreUnused (c);
    }

    void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& cb) override
    {
        auto r = juce::Rectangle<float> (0.f, 0.f, (float) w, (float) h).reduced (0.5f);
        g.setColour (cb.findColour (juce::ComboBox::backgroundColourId));
        g.fillRoundedRectangle (r, 9.f);
        g.setColour (cb.findColour (juce::ComboBox::outlineColourId));
        g.drawRoundedRectangle (r, 9.f, 1.f);
        juce::Path p;
        const float ax = (float) w - 15.f, ay = (float) h * 0.5f;
        p.startNewSubPath (ax - 4.f, ay - 2.f); p.lineTo (ax, ay + 2.f); p.lineTo (ax + 4.f, ay - 2.f);
        g.setColour (cb.findColour (juce::ComboBox::arrowColourId));
        g.strokePath (p, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    void positionComboBoxText (juce::ComboBox& cb, juce::Label& l) override
    {
        l.setBounds (12, 1, cb.getWidth() - 34, cb.getHeight() - 2);
        l.setFont (getComboBoxFont (cb));
    }

    void fillTextEditorBackground (juce::Graphics& g, int w, int h, juce::TextEditor& t) override
    {
        g.setColour (t.findColour (juce::TextEditor::backgroundColourId));
        g.fillRoundedRectangle (0.f, 0.f, (float) w, (float) h, 9.f);
    }
    void drawTextEditorOutline (juce::Graphics& g, int w, int h, juce::TextEditor& t) override
    {
        g.setColour (t.findColour (t.hasKeyboardFocus (true) ? juce::TextEditor::focusedOutlineColourId
                                                              : juce::TextEditor::outlineColourId));
        g.drawRoundedRectangle (0.5f, 0.5f, (float) w - 1.f, (float) h - 1.f, 9.f, 1.f);
    }

    void drawCallOutBoxBackground (juce::CallOutBox&, juce::Graphics& g, const juce::Path& path, juce::Image&) override
    {
        g.setColour (Pal::card);
        g.fillPath (path);
        g.setColour (Pal::line.brighter (0.2f));
        g.strokePath (path, juce::PathStrokeType (1.f));
    }
};

// Döner düğme: ortasında parametre ikonu, altında değer ve isim. Dikey sürükle / tekerlek / çift tık = varsayılan.
struct Knob : juce::Slider, private juce::Timer
{
    juce::String name, suffix;
    juce::Path icon;
    juce::Colour col { Pal::accent };
    int decimals = 2;
    std::function<juce::String (double)> fmt;   // özel değer yazısı (ör. Pan: L 40% / C / R 40%)
    std::function<void()> onRightClick;         // sağ tık (otomasyon)
    bool toggle = false;                        // açık / kapalı düğmesi (Ping Pong): tık = değiştir, sürükleme yok
    bool hasAuto = false, autoLive = false;     // kontrolde otomasyon eğrisi var (köşede nokta) / çalarken eğri şu an etkin
    double autoValue = 0.0;                     // etkinken otomasyonun o anki değeri: yay, ibre ve yazı bunu gösterir (knob'un kendi değeri = ayar, değişmez)

    // String(double, 0) JUCE'ta "gerektiği kadar basamak" demek (25.0423): 0 basamakta tamsayıya yuvarla
    juce::String text (double v) const { return fmt ? fmt (v) : (decimals == 0 ? juce::String (juce::roundToInt (v)) : juce::String (v, decimals)) + suffix; }

    void setAuto (bool has, bool live, double v)
    {
        if (has == hasAuto && live == autoLive && (! live || v == autoValue)) return;
        hasAuto = has; autoLive = live; autoValue = v;
        repaint();
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        rightDown = e.mods.isPopupMenu();
        if (rightDown) { if (onRightClick) onRightClick(); return; }
        if (toggle) { toggleDown = true; setValue (getValue() > 0.5 ? 0.0 : 1.0, juce::sendNotificationSync); return; }
        juce::Slider::mouseDown (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override { if (! rightDown && ! toggleDown) juce::Slider::mouseDrag (e); }
    void mouseUp (const juce::MouseEvent& e) override { if (! rightDown && ! toggleDown) juce::Slider::mouseUp (e); rightDown = toggleDown = false; }
    void mouseDoubleClick (const juce::MouseEvent& e) override { if (! e.mods.isPopupMenu() && ! toggle) juce::Slider::mouseDoubleClick (e); }

    ~Knob() override { stopTimer(); if (wheelOpen) if (auto* h = FxHistory::peek()) h->endGesture(); }

    // Undo/Redo: sürükleme, çift tık ve tekerlek serisi tek işlem (Slider her tekerlek tıkını ayrı sürükleme sayar, o yüzden 350 ms birleştirilir)
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (! wheelOpen) { wheelOpen = true; FxHistory::get().beginGesture(); }
        startTimer (350);
        juce::Slider::mouseWheelMove (e, w);
    }
    void timerCallback() override
    {
        stopTimer();
        if (wheelOpen) { wheelOpen = false; if (auto* h = FxHistory::peek()) h->endGesture(); }
    }

    Knob()
    {
        onDragStart = [] { FxHistory::get().beginGesture(); };
        onDragEnd   = [] { if (auto* h = FxHistory::peek()) h->endGesture(); };
        setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        setMouseDragSensitivity (160);
        setScrollWheelEnabled (true);
    }

    void paint (juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        const float d = juce::jmin (b.getWidth(), b.getHeight() - 32.f);
        const juce::Rectangle<float> k (b.getCentreX() - d * 0.5f, b.getY() + 2.f, d, d);
        const auto c = k.getCentre();
        const float R = d * 0.5f - 3.f, a0 = juce::MathConstants<float>::pi * 1.25f, a1 = juce::MathConstants<float>::pi * 2.75f;
        const double shown = autoLive ? autoValue : getValue();
        const float prop = (float) valueToProportionOfLength (juce::jlimit (getMinimum(), getMaximum(), shown)), ang = a0 + prop * (a1 - a0);
        const bool hot = isMouseOverOrDragging();
        const auto stroke = [] (float w) { return juce::PathStrokeType (w, juce::PathStrokeType::curved, juce::PathStrokeType::rounded); };

        // halka: çukur yuva + parlayan değer yayı
        juce::Path track, val;
        track.addCentredArc (c.x, c.y, R, R, 0.f, a0, a1, true);
        val.addCentredArc (c.x, c.y, R, R, 0.f, a0, ang, true);
        g.setColour (juce::Colours::black.withAlpha (0.38f));
        g.strokePath (track, stroke (5.f));
        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.strokePath (track, stroke (3.f));
        if (prop > 0.001f)
        {
            g.setColour (col.withAlpha (hot ? 0.30f : 0.18f));
            g.strokePath (val, stroke (8.f));
            g.setGradientFill (juce::ColourGradient (col.brighter (0.4f), k.getX(), k.getBottom(), col, k.getRight(), k.getY(), false));
            g.strokePath (val, stroke (3.f));
        }

        // gövde: gölgeli, üstten ışık alan yüzey
        const auto face = k.reduced (9.f);
        juce::Path fp; fp.addEllipse (face);
        juce::DropShadow (juce::Colours::black.withAlpha (0.6f), 10, { 0, 4 }).drawForPath (g, fp);
        g.setGradientFill (juce::ColourGradient (Pal::field.brighter (hot ? 0.5f : 0.36f), face.getCentreX(), face.getY(),
                                                 Pal::card.darker (0.5f), face.getCentreX(), face.getBottom(), false));
        g.fillEllipse (face);
        g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.32f), 0.f, face.getY(), juce::Colours::white.withAlpha (0.03f), 0.f, face.getBottom(), false));
        g.drawEllipse (face.reduced (0.5f), 1.f);
        const auto dish = face.reduced (3.5f);   // içe çökük disk
        g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.30f), 0.f, dish.getY(), juce::Colours::white.withAlpha (0.05f), 0.f, dish.getBottom(), false));
        g.fillEllipse (dish);
        g.setColour (hot ? juce::Colours::white : Pal::text.withAlpha (0.82f));
        g.fillPath (icon, icon.getTransformToScaleToFit (face.reduced (face.getWidth() * 0.28f), true));

        const float px = c.x + R * std::sin (ang), py = c.y - R * std::cos (ang);   // ibre
        g.setColour (col.withAlpha (0.4f));
        g.fillEllipse (px - 5.f, py - 5.f, 10.f, 10.f);
        g.setColour (juce::Colours::white);
        g.fillEllipse (px - 2.8f, py - 2.8f, 5.6f, 5.6f);
        if (hasAuto)   // otomasyon var: köşede nokta, eğri etkinken dolu beyaz
        {
            g.setColour (autoLive ? juce::Colours::white : col.withAlpha (0.8f));
            g.fillEllipse (k.getRight() - 4.f, k.getY() + 2.f, 6.f, 6.f);
        }

        auto txt = b.withTop (k.getBottom() + 1.f).toNearestInt();
        g.setColour (Pal::text);
        g.setFont (monoFont (12.f));
        g.drawText (text (shown), txt.removeFromTop (15), juce::Justification::centred, false);
        g.setColour (Pal::dim);
        g.setFont (uiFont (11.5f).withExtraKerningFactor (0.02f));
        g.drawText (name, txt, juce::Justification::centredTop, false);
    }

private:
    bool rightDown = false, toggleDown = false, wheelOpen = false;
};
