#pragma once
#include "Shared.h"
#include <functional>

class TimelineComponent : public juce::Component, private juce::Timer
{
public:
    explicit TimelineComponent (std::shared_ptr<TrackState> own) : ownTrack (std::move (own))
    {
        setWantsKeyboardFocus (true);
        startTimerHz (30);
    }
    ~TimelineComponent() override { stopTimer(); }

    std::function<void()> onSelectionChanged;

    void setShowAll (bool b) { showAll = b; repaint(); }

    bool getSelected (std::shared_ptr<TrackState>& t, Effect& out) const
    {
        t = selTrack.lock();
        if (t == nullptr) return false;
        auto fx = t->getEffects();
        for (const auto& e : *fx)
            if (e.id == selId) { out = e; return true; }
        return false;
    }

    void modify (const std::shared_ptr<TrackState>& t, int id, const std::function<void (Effect&)>& fn)
    {
        auto v = *t->getEffects();
        for (auto& e : v)
            if (e.id == id)
            {
                fn (e);
                e.start = juce::jmax (0.0, e.start);
                e.length = juce::jlimit (0.05, fxInfo (e.type).maxLen, e.length);
                break;
            }
        t->setEffects (std::move (v));
        repaint();
    }

    void select (std::shared_ptr<TrackState> t, int id)
    {
        selTrack = t; selId = id;
        if (onSelectionChanged) onSelectionChanged();
        repaint();
    }

    void deleteSelected()
    {
        auto t = selTrack.lock();
        if (t == nullptr) return;
        auto v = *t->getEffects();
        v.erase (std::remove_if (v.begin(), v.end(), [this] (const Effect& e) { return e.id == selId; }), v.end());
        t->setEffects (std::move (v));
        select (nullptr, -1);
    }

    void duplicateSelected()
    {
        std::shared_ptr<TrackState> t; Effect e;
        if (! getSelected (t, e)) return;
        auto v = *t->getEffects();
        e.id = nextEffectId(); e.start += e.length;
        v.push_back (e);
        t->setEffects (std::move (v));
        select (t, e.id);
    }

    void addEffect (const std::shared_ptr<TrackState>& t, int type, double start)
    {
        auto v = *t->getEffects();
        auto e = makeEffect (type, juce::jmax (0.0, start));
        v.push_back (e);
        t->setEffects (std::move (v));
        select (t, e.id);
    }

    //==============================================================
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1b1b1f));
        auto tracks = visibleTracks();
        const int lh = laneHeight ((int) tracks.size());

        for (size_t i = 0; i < tracks.size(); ++i)
            drawLane (g, tracks[i], juce::Rectangle<int> (0, rulerH + (int) i * lh, getWidth(), lh));

        drawRuler (g);

        const float px = (float) timeToX (ownTrack->playTime.load());
        if (px >= headerW)
        {
            g.setColour (juce::Colour (0xffff4d4d));
            g.drawVerticalLine ((int) px, 0.f, (float) getHeight());
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        const auto h = hitTest (e.getPosition());
        dragMode = 0; panning = false;

        if (e.mods.isPopupMenu())
        {
            if (h.id >= 0) select (h.track, h.id);
            if (h.track != nullptr) showMenu (h, xToTime (e.x));
            return;
        }
        if (h.id >= 0)
        {
            select (h.track, h.id);
            dragTrack = h.track; dragId = h.id; dragMode = h.part;
            dragT0 = xToTime (e.x);
            auto fx = h.track->getEffects();
            for (const auto& f : *fx)
                if (f.id == h.id) { origStart = f.start; origLen = f.length; }
        }
        else
        {
            select (nullptr, -1);
            panning = true; panX0 = e.x; panView0 = viewStart;
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (panning)
        {
            viewStart = juce::jmax (0.0, panView0 - (e.x - panX0) / pps);
            repaint();
            return;
        }
        if (dragMode == 0 || dragTrack == nullptr) return;

        const double dt = xToTime (e.x) - dragT0, os = origStart, ol = origLen;
        const int mode = dragMode;
        modify (dragTrack, dragId, [mode, os, ol, dt] (Effect& f)
        {
            if (mode == 1) f.start = os + dt;
            else if (mode == 2) { const double ns = juce::jlimit (0.0, os + ol - 0.05, os + dt); f.start = ns; f.length = os + ol - ns; }
            else f.length = ol + dt;
        });
    }

    void mouseUp (const juce::MouseEvent&) override { dragMode = 0; panning = false; dragTrack = nullptr; }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto h = hitTest (e.getPosition());
        setMouseCursor (h.part >= 2 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (e.mods.isShiftDown() || std::abs (w.deltaX) > std::abs (w.deltaY))
        {
            const float d = std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY;
            viewStart = juce::jmax (0.0, viewStart - d * 400.0 / pps);
        }
        else
        {
            const double tm = xToTime (e.x);
            pps = juce::jlimit (2.0, 1500.0, pps * std::exp ((double) w.deltaY * 1.5));
            viewStart = juce::jmax (0.0, tm - (e.x - headerW) / pps);
        }
        repaint();
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) { deleteSelected(); return true; }
        return false;
    }

private:
    static constexpr int headerW = 110, rulerH = 26;

    std::shared_ptr<TrackState> ownTrack, dragTrack;
    std::weak_ptr<TrackState> selTrack;
    int selId = -1, dragId = -1, dragMode = 0;   // 1 gövde, 2 sol, 3 sağ
    bool showAll = false, panning = false;
    double viewStart = 0.0, pps = 80.0, dragT0 = 0, origStart = 0, origLen = 0, panView0 = 0;
    int panX0 = 0;

    struct Hit { std::shared_ptr<TrackState> track; int id = -1, part = 0; };

    std::vector<std::shared_ptr<TrackState>> visibleTracks()
    {
        if (! showAll) return { ownTrack };
        auto all = Registry::get().list();
        if (all.empty()) all.push_back (ownTrack);
        return all;
    }

    int laneHeight (int n) const { return juce::jlimit (60, 180, (getHeight() - rulerH) / juce::jmax (1, n)); }
    double timeToX (double t) const { return headerW + (t - viewStart) * pps; }
    double xToTime (double x) const { return viewStart + (x - headerW) / pps; }

    // üst üste binen efektler ayrı satırlara dizilir
    static int layoutRows (const std::vector<Effect>& v, std::vector<int>& rowOf)
    {
        std::vector<double> rowEnd;
        rowOf.assign (v.size(), 0);
        for (size_t i = 0; i < v.size(); ++i)
        {
            size_t r = 0;
            while (r < rowEnd.size() && rowEnd[r] > v[i].start) ++r;
            if (r == rowEnd.size()) rowEnd.push_back (0.0);
            rowEnd[r] = v[i].start + v[i].length;
            rowOf[i] = (int) r;
        }
        return (int) rowEnd.size();
    }

    juce::Rectangle<float> bubbleRect (const Effect& e, int laneY, int lh, int row, int rows) const
    {
        const float rh = (float) (lh - 12) / (float) juce::jmax (1, rows);
        const float x1 = (float) timeToX (e.start), x2 = (float) timeToX (e.start + e.length);
        return { x1, (float) laneY + 6.f + rh * (float) row, juce::jmax (4.f, x2 - x1), rh - 2.f };
    }

    Hit hitTest (juce::Point<int> p)
    {
        Hit h;
        auto tracks = visibleTracks();
        const int lh = laneHeight ((int) tracks.size());
        if (p.x < headerW || p.y < rulerH) return h;
        const int lane = (p.y - rulerH) / lh;
        if (lane < 0 || lane >= (int) tracks.size()) return h;

        h.track = tracks[(size_t) lane];
        auto fx = h.track->getEffects();
        std::vector<int> rowOf;
        const int rows = layoutRows (*fx, rowOf);
        for (int i = (int) fx->size() - 1; i >= 0; --i)
        {
            const auto& e = (*fx)[(size_t) i];
            const auto r = bubbleRect (e, rulerH + lane * lh, lh, rowOf[(size_t) i], rows);
            if (r.contains ((float) p.x, (float) p.y))
            {
                h.id = e.id; h.part = 1;
                if (p.x <= r.getX() + 7) h.part = 2;
                else if (p.x >= r.getRight() - 7) h.part = 3;
                break;
            }
        }
        return h;
    }

    void showMenu (const Hit& h, double t)
    {
        juce::PopupMenu add, m;
        for (int i = 0; i < NumFx; ++i) add.addItem (10 + i, TR (fxInfo (i).name));
        m.addSubMenu (TR ("Efekt ekle"), add);
        if (h.id >= 0)
        {
            m.addSeparator();
            m.addItem (1, TR ("Çoğalt"));
            m.addItem (2, TR ("Sil"));
        }
        juce::Component::SafePointer<TimelineComponent> safe (this);
        auto track = h.track; const int id = h.id;
        m.showMenuAsync (juce::PopupMenu::Options(), [safe, track, id, t] (int r)
        {
            if (safe == nullptr || r == 0) return;
            if (r >= 10) safe->addEffect (track, r - 10, t);
            else { safe->select (track, id); if (r == 1) safe->duplicateSelected(); else safe->deleteSelected(); }
        });
    }

    void timerCallback() override
    {
        if (ownTrack->playing.load() && ! panning && dragMode == 0)
        {
            const double ph = ownTrack->playTime.load(), vis = (getWidth() - headerW) / pps;
            if (ph > viewStart + vis * 0.95 || ph < viewStart) viewStart = juce::jmax (0.0, ph - vis * 0.1);
        }
        repaint();
    }

    //==============================================================
    void drawRuler (juce::Graphics& g)
    {
        g.setColour (juce::Colour (0xff2a2a31));
        g.fillRect (headerW, 0, getWidth() - headerW, rulerH);

        static const double steps[] = { 0.1, 0.25, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600 };
        double step = steps[12];
        for (double s : steps) if (s * pps >= 70.0) { step = s; break; }

        g.setFont (11.f);
        for (double t = std::ceil (viewStart / step) * step; timeToX (t) < getWidth(); t += step)
        {
            const int x = (int) timeToX (t);
            g.setColour (juce::Colour (0xff6a6a75));
            g.drawVerticalLine (x, (float) rulerH - 8.f, (float) rulerH);
            g.setColour (juce::Colour (0xffb0b0ba));
            g.drawText (juce::String::formatted ("%d:%04.1f", (int) (t / 60.0), std::fmod (t, 60.0)),
                        x + 3, 2, 60, 16, juce::Justification::left, false);
        }
    }

    void drawLane (juce::Graphics& g, const std::shared_ptr<TrackState>& tr, juce::Rectangle<int> r)
    {
        auto head = r.removeFromLeft (headerW);
        g.setColour (juce::Colour (0xff25252b));
        g.fillRect (head);
        g.setColour (juce::Colours::white);
        g.setFont (13.f);
        g.drawText (tr->name + (tr == ownTrack ? TR (" (bu)") : juce::String()), head.reduced (8, 6).removeFromTop (18),
                    juce::Justification::left, true);

        g.setColour (juce::Colour (0xff202026));
        g.fillRect (r);
        g.setColour (juce::Colour (0xff0e0e10));
        g.drawHorizontalLine (r.getBottom() - 1, 0.f, (float) getWidth());

        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (r);

        // waveform
        const float mid = (float) r.getCentreY(), half = (float) r.getHeight() * 0.5f - 8.f;
        g.setColour (juce::Colour (0xff3a3a44));
        g.drawHorizontalLine ((int) mid, (float) r.getX(), (float) r.getRight());
        bool any = false;
        g.setColour (juce::Colour (0xff62b0ee));
        for (int x = r.getX(); x < r.getRight(); ++x)
        {
            const int b0 = (int) std::floor (xToTime (x) / TrackState::kBucketSec);
            const int b1 = juce::jmax (b0, (int) std::floor (xToTime (x + 1) / TrackState::kBucketSec));
            float pk = -1.f;
            for (int b = juce::jmax (0, b0); b <= b1 && b < TrackState::kBuckets; ++b)
                pk = juce::jmax (pk, tr->peaks[(size_t) b].load (std::memory_order_relaxed));
            if (pk < 0.f) continue;
            any = true;
            const float a = juce::jmin (1.f, std::sqrt (pk)) * half;
            g.drawVerticalLine (x, mid - a, mid + a);
        }
        if (! any)
        {
            g.setColour (juce::Colour (0xff80808c));
            g.setFont (12.f);
            g.drawText (TR ("Waveform, track oynatılırken çizilir — oynat."), r, juce::Justification::centred);
        }

        // efektler
        auto fx = tr->getEffects();
        std::vector<int> rowOf;
        const int rows = layoutRows (*fx, rowOf);
        for (size_t i = 0; i < fx->size(); ++i)
        {
            const auto& e = (*fx)[i];
            const auto col = juce::Colour (fxInfo (e.type).colour);
            const auto b = bubbleRect (e, r.getY(), r.getHeight(), rowOf[i], rows);
            const bool sel = e.id == selId && tr == selTrack.lock();

            if (e.type == ReverseReverb)   // swell bölgesi (efektten önce)
            {
                const float gx = (float) timeToX (e.start - e.length);
                g.setGradientFill (juce::ColourGradient (col.withAlpha (0.f), gx, 0.f, col.withAlpha (0.3f), b.getX(), 0.f, false));
                g.fillRect (gx, b.getY(), b.getX() - gx, b.getHeight());
            }

            g.setColour (col.withAlpha (0.28f));
            g.fillRoundedRectangle (b, 8.f);
            g.setColour (col);
            g.fillRoundedRectangle (b.withHeight (juce::jmin (18.f, b.getHeight())), 8.f);
            g.setColour (sel ? juce::Colours::white : col);
            g.drawRoundedRectangle (b.reduced (0.5f), 8.f, sel ? 2.5f : 1.5f);

            g.setColour (juce::Colours::white);
            g.setFont (12.f);
            g.drawText (TR (fxInfo (e.type).name), b.withHeight (18.f).reduced (7.f, 0.f).toNearestInt(),
                        juce::Justification::centredLeft, true);

            if (sel)   // yeniden boyutlandırma tutamaçları
            {
                g.setColour (juce::Colours::white);
                g.fillRoundedRectangle (b.getX() + 1.f, b.getCentreY() - 10.f, 4.f, 20.f, 2.f);
                g.fillRoundedRectangle (b.getRight() - 5.f, b.getCentreY() - 10.f, 4.f, 20.f, 2.f);
            }
        }
    }
};
