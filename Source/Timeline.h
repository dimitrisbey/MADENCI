#pragma once
#include "Shared.h"
#include "Look.h"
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
    std::function<void()> onNoSeekOutput;   // atlama için MIDI çıkışı seçili değil

    // host konumunu değiştir (MMC Locate); host durmuşsa çizgi hemen yeni yere gider
    void seekTo (double t)
    {
        t = juce::jmax (0.0, t);
        pendingT = t; pendingValid = true; pendingSnap = ownTrack->playTime.load();
        if (! HostSeek::get().locate (t) && onNoSeekOutput) onNoSeekOutput();
    }

    // Bölgenin kaynağını önbelleğe almak için host'u MMC ile oraya götürüp oynatır, bitince eski konuma döner.
    void prime (double start, double len)
    {
        if (! HostSeek::get().isOpen()) { if (onNoSeekOutput) onNoSeekOutput(); return; }
        primeBack = ownTrack->playTime.load();
        primeStart = juce::jmax (0.0, start - 0.1);
        primeEnd = start + juce::jmin (len, 0.9) + 0.15;
        primeRan = false; priming = true;
        primeDeadline = juce::Time::getMillisecondCounter() + (juce::uint32) ((primeEnd - primeStart + 4.0) * 1000.0);
        seekTo (primeStart);
        HostSeek::get().command (0x02);
    }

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
        g.fillAll (Pal::bg);
        auto tracks = visibleTracks();
        const int lh = laneHeight ((int) tracks.size());

        for (size_t i = 0; i < tracks.size(); ++i)
            drawLane (g, tracks[i], juce::Rectangle<int> (0, rulerH + (int) i * lh, getWidth(), lh), (int) i);

        drawRuler (g);

        const double t = pendingValid ? pendingT : ownTrack->playTime.load();
        const float px = (float) timeToX (t);
        if (px >= (float) headerW)
        {
            g.setColour (Pal::head.withAlpha (0.18f));
            g.fillRect (px - 3.f, (float) rulerH, 6.f, (float) (getHeight() - rulerH));
            g.setColour (Pal::head);
            g.fillRect (px - 0.75f, 0.f, 1.5f, (float) getHeight());
            juce::Path tri;
            tri.addTriangle (px - 6.f, 0.f, px + 6.f, 0.f, px, 10.f);
            g.fillPath (tri);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        const auto h = hitTest (e.getPosition());
        dragMode = 0; panning = false; scrubbing = false; emptyClick = false;

        if (e.y < rulerH && e.x >= headerW && ! e.mods.isPopupMenu())
        {
            scrubbing = true; lastScrubMs = juce::Time::getMillisecondCounter();
            seekTo (xToTime (e.x));
            return;
        }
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
            panning = true; emptyClick = e.x >= headerW && e.y >= rulerH; panX0 = e.x; panView0 = viewStart;
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (scrubbing)
        {
            const auto now = juce::Time::getMillisecondCounter();
            if (now - lastScrubMs >= 40) { lastScrubMs = now; seekTo (xToTime (e.x)); }
            else { pendingT = juce::jmax (0.0, xToTime (e.x)); pendingValid = true; }
            return;
        }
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

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (scrubbing) seekTo (xToTime (e.x));
        else if (panning && emptyClick && ! e.mouseWasDraggedSinceMouseDown()) seekTo (xToTime (e.x));   // boş alana tık = atla
        dragMode = 0; panning = false; scrubbing = false; emptyClick = false; dragTrack = nullptr;
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto h = hitTest (e.getPosition());
        const bool ruler = e.y < rulerH && e.x >= headerW;
        setMouseCursor (h.part >= 2 ? juce::MouseCursor::LeftRightResizeCursor
                                    : ruler ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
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
    // seçim ve görünüm track'te durur: editör kapanıp açılınca korunur
    std::weak_ptr<TrackState>& selTrack = ownTrack->ui.selTrack;
    int& selId = ownTrack->ui.selId;
    double& viewStart = ownTrack->ui.viewStart;
    double& pps = ownTrack->ui.pps;
    int dragId = -1, dragMode = 0;   // 1 gövde, 2 sol, 3 sağ
    bool panning = false, scrubbing = false, emptyClick = false, pendingValid = false;
    bool priming = false, primeRan = false;
    double pendingT = 0.0, pendingSnap = 0.0, primeBack = 0.0, primeStart = 0.0, primeEnd = 0.0;
    juce::uint32 lastScrubMs = 0, primeDeadline = 0;
    double dragT0 = 0, origStart = 0, origLen = 0, panView0 = 0;
    int panX0 = 0;

    struct Hit { std::shared_ptr<TrackState> track; int id = -1, part = 0; };

    std::vector<std::shared_ptr<TrackState>> visibleTracks()
    {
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
        if (priming)
        {
            const double pt = ownTrack->playTime.load();
            if (ownTrack->playing.load() && pt >= primeStart - 0.05 && pt < primeEnd) primeRan = true;
            if ((primeRan && pt >= primeEnd) || juce::Time::getMillisecondCounter() > primeDeadline)
            {
                HostSeek::get().command (0x01);
                priming = false;
                seekTo (primeBack);
            }
        }
        if (pendingValid && ! scrubbing && ownTrack->playTime.load() != pendingSnap) pendingValid = false;   // host hareket etti
        if (ownTrack->playing.load() && ! panning && dragMode == 0)
        {
            const double ph = ownTrack->playTime.load(), vis = (getWidth() - headerW) / pps;
            if (ph > viewStart + vis * 0.95 || ph < viewStart) viewStart = juce::jmax (0.0, ph - vis * 0.1);
        }
        repaint();
    }

    //==============================================================
    double rulerStep() const
    {
        static const double steps[] = { 0.1, 0.25, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600 };
        for (double s : steps) if (s * pps >= 70.0) return s;
        return 600.0;
    }

    void drawRuler (juce::Graphics& g)
    {
        g.setColour (Pal::panel);
        g.fillRect (0, 0, getWidth(), rulerH);
        g.setColour (Pal::stroke);
        g.drawHorizontalLine (rulerH - 1, 0.f, (float) getWidth());
        g.setColour (Pal::dim);
        g.setFont (juce::FontOptions (11.f, juce::Font::bold));
        g.drawText (TR ("ZAMAN"), 12, 0, headerW - 16, rulerH, juce::Justification::centredLeft, false);

        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (headerW, 0, getWidth() - headerW, rulerH);

        const double step = rulerStep();
        g.setFont (11.f);
        for (double t = std::floor (viewStart / step) * step; timeToX (t) < getWidth(); t += step)
        {
            const int x = (int) timeToX (t);
            g.setColour (Pal::dim.withAlpha (0.8f));
            g.drawVerticalLine (x, (float) rulerH - 10.f, (float) rulerH - 1.f);
            for (int k = 1; k < 4; ++k)
            {
                g.setColour (Pal::dim.withAlpha (0.4f));
                g.drawVerticalLine ((int) timeToX (t + step * k / 4.0), (float) rulerH - 5.f, (float) rulerH - 1.f);
            }
            g.setColour (Pal::dim.brighter (0.4f));
            g.drawText (juce::String::formatted ("%d:%04.1f", (int) (t / 60.0), std::fmod (t, 60.0)),
                        x + 4, 2, 60, 14, juce::Justification::left, false);
        }
    }

    void drawLane (juce::Graphics& g, const std::shared_ptr<TrackState>& tr, juce::Rectangle<int> r, int index)
    {
        auto head = r.removeFromLeft (headerW);
        g.setColour (Pal::panel);
        g.fillRect (head);
        g.setColour (Pal::stroke);
        g.drawVerticalLine (head.getRight() - 1, (float) head.getY(), (float) head.getBottom());

        const bool own = tr == ownTrack;
        g.setColour (own ? Pal::wave : Pal::dim);
        g.fillEllipse ((float) head.getX() + 12.f, (float) head.getY() + 13.f, 8.f, 8.f);
        g.setColour (Pal::text);
        g.setFont (juce::FontOptions (13.f, juce::Font::bold));
        g.drawText (tr->name, head.getX() + 26, head.getY() + 8, head.getWidth() - 32, 18, juce::Justification::left, true);
        if (own)
        {
            g.setColour (Pal::accent.withAlpha (0.25f));
            g.fillRoundedRectangle ((float) head.getX() + 12.f, (float) head.getY() + 32.f, 28.f, 16.f, 8.f);
            g.setColour (Pal::accent.brighter (0.5f));
            g.setFont (juce::FontOptions (10.f, juce::Font::bold));
            g.drawText (TR ("BU"), head.getX() + 12, head.getY() + 32, 28, 16, juce::Justification::centred, false);
        }

        g.setColour (index % 2 ? juce::Colour (0xff131318) : juce::Colour (0xff15151a));
        g.fillRect (r);
        g.setColour (Pal::stroke);
        g.drawHorizontalLine (r.getBottom() - 1, 0.f, (float) getWidth());

        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (r);

        // grid
        const double step = rulerStep();
        g.setColour (juce::Colours::white.withAlpha (0.04f));
        for (double t = std::floor (viewStart / step) * step; timeToX (t) < getWidth(); t += step)
            g.drawVerticalLine ((int) timeToX (t), (float) r.getY(), (float) r.getBottom());

        // waveform
        const float mid = (float) r.getCentreY(), half = (float) r.getHeight() * 0.5f - 8.f;
        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawHorizontalLine ((int) mid, (float) r.getX(), (float) r.getRight());
        bool any = false;
        const auto wc = own ? Pal::wave : Pal::dim;
        for (int x = r.getX(); x < r.getRight(); ++x)
        {
            const int b0 = (int) std::floor (xToTime (x) / TrackState::kBucketSec);
            const int b1 = juce::jmax (b0, (int) std::floor (xToTime (x + 1) / TrackState::kBucketSec));
            float pk = -1.f;
            for (int b = juce::jmax (0, b0); b <= b1 && b < TrackState::kBuckets; ++b)
                pk = juce::jmax (pk, tr->peaks[(size_t) b].load (std::memory_order_relaxed));
            if (pk < 0.f) continue;
            any = true;
            const float a = juce::jmax (0.5f, juce::jmin (1.f, std::sqrt (pk)) * half);
            g.setColour (wc.withAlpha (0.28f));
            g.drawVerticalLine (x, mid - a - 1.f, mid + a + 1.f);
            g.setColour (wc.withAlpha (0.9f));
            g.drawVerticalLine (x, mid - a, mid + a);
        }
        if (! any)
        {
            g.setColour (Pal::dim);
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
            const bool ready = e.type != ReverseReverb || tr->isReady (e.id);

            if (e.type == ReverseReverb)   // swell bölgesi (efektten önce)
            {
                const float gx = (float) timeToX (e.start - e.length);
                g.setGradientFill (juce::ColourGradient (col.withAlpha (0.f), gx, 0.f,
                                                         col.withAlpha (ready ? 0.32f : 0.09f), b.getX(), 0.f, false));
                g.fillRoundedRectangle (gx, b.getY(), b.getX() - gx + 6.f, b.getHeight(), 6.f);
            }

            if (sel)
            {
                g.setColour (col.withAlpha (0.25f));
                g.fillRoundedRectangle (b.expanded (3.f), 9.f);
            }
            g.setColour (col.withAlpha (0.2f));
            g.fillRoundedRectangle (b, 7.f);
            const auto hb = b.withHeight (juce::jmin (20.f, b.getHeight()));
            g.setGradientFill (juce::ColourGradient (col.brighter (0.15f), 0.f, hb.getY(), col.darker (0.25f), 0.f, hb.getBottom(), false));
            g.fillRoundedRectangle (hb, 7.f);
            g.setColour (sel ? juce::Colours::white : col.withAlpha (0.9f));
            g.drawRoundedRectangle (b.reduced (0.5f), 7.f, sel ? 2.f : 1.f);

            g.setColour (juce::Colours::white);
            g.setFont (juce::FontOptions (12.f, juce::Font::bold));
            g.drawText (TR (fxInfo (e.type).name) + (ready ? juce::String() : TR (" · önce oynat")),
                        hb.reduced (8.f, 0.f).toNearestInt(), juce::Justification::centredLeft, true);

            if (sel)   // yeniden boyutlandırma tutamaçları
            {
                g.setColour (juce::Colours::white);
                g.fillRoundedRectangle (b.getX() + 2.f, b.getCentreY() - 9.f, 3.f, 18.f, 1.5f);
                g.fillRoundedRectangle (b.getRight() - 5.f, b.getCentreY() - 9.f, 3.f, 18.f, 1.5f);
            }
        }
    }
};
