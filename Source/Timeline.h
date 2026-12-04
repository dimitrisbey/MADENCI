#pragma once
#include "Shared.h"
#include "Look.h"
#include <functional>
#include <map>

class TimelineComponent : public juce::Component, private juce::Timer
{
public:
    explicit TimelineComponent (std::shared_ptr<TrackState> own) : ownTrack (std::move (own))
    {
        setWantsKeyboardFocus (true);
        startTimerHz (30);
    }
    ~TimelineComponent() override { cancelJob(); ownTrack->calib = false; stopTimer(); }

    std::function<void()> onSelectionChanged;
    std::function<void()> onNoSeekOutput;   // atlama / transport için MIDI çıkışı seçili değil
    bool loopOn = false;                    // seçili efektin etrafını döngüye al (MMC Locate ile)

    //==============================================================
    // Transport (hepsi MMC üzerinden host'a gider)

    bool isPlayingNow() const { return ownTrack->isPlaying(); }

    // İmlecin gösterdiği (DUYULAN) konum: host'un işlediği konum değil, ses cihazı gecikmesi kadar geride
    double shownTime() const
    {
        if (ownTrack->isPlaying()) return clock;
        return pendingValid ? pendingT : ownTrack->playTime.load();
    }

    // host konumunu değiştir (MMC Locate); host durmuşsa çizgi hemen yeni yere gider
    void seekTo (double t) { cancelJob(); aud = false; rawSeek (t); }

    void togglePlay()
    {
        if (! HostSeek::get().isOpen()) { noSeek(); return; }
        cancelJob(); aud = false;
        if (ownTrack->isPlaying()) HostSeek::get().stop(); else HostSeek::get().play();
    }

    // Seçili efektin etrafını (efektten önceki kısım dahil) çalar; döngü açıksa durmadan tekrarlar
    void audition()
    {
        Range r;
        if (! auditionRange (r)) return;
        if (! HostSeek::get().isOpen()) { noSeek(); return; }
        cancelJob();
        rawSeek (r.a);
        HostSeek::get().play();
        aud = true; audStart = juce::Time::getMillisecondCounter(); cool = audStart + 600;
    }

    //==============================================================
    // Kaynak taraması: reverse reverb / stutter, efektten ÖNCE çaldığı için kaynağın (efektten sonraki ses) önceden duyulmuş olmasını ister.
    // Eksik aralıklar host MMC ile oynatılarak (vokal susturulmuş) yakalanır, bitince eski konuma dönülür.

    bool busy() const { return jobOn; }
    juce::String jobText() const
    {
        return jobOn ? TR ("Kaynak taranıyor ") + juce::String (job.i + 1) + "/" + juce::String ((int) job.q.size()) : juce::String();
    }
    void cancelJob()
    {
        if (! jobOn) return;
        jobOn = false;
        gSilentUntil = 0;
        HostSeek::get().stop();
    }

    void primeSelected()   // seçili efektin kaynağını (zaten duyulmuş olsa bile) yeniden tara
    {
        std::shared_ptr<TrackState> t; Effect e;
        if (getSelected (t, e)) runJob (missingRanges (&e));
    }
    void scanView()        // görünen aralığı baştan sona oynatıp tüm vokalin waveform'unu ve kaynağını yakala
    {
        runJob ({ { juce::jmax (0.0, viewStart), viewStart + (getWidth() - headerW) / pps } });
    }

    //==============================================================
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
        touch();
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
        touch();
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
        touch();
    }

    void addEffect (const std::shared_ptr<TrackState>& t, int type, double start)
    {
        auto v = *t->getEffects();
        auto e = makeEffect (type, juce::jmax (0.0, start));
        v.push_back (e);
        t->setEffects (std::move (v));
        select (t, e.id);
        touch();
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

        const double t = shownTime();
        const float px = (float) timeToX (t);
        if (px >= (float) headerW && px <= (float) getWidth())
        {
            if (ownTrack->calib)   // kalibrasyon: her tam saniyede parlama; ses tıkıyla aynı anda görünmeli
            {
                const double ph = t - std::floor (t);
                if (ph < 0.12)
                {
                    g.setColour (Pal::warn.withAlpha ((float) (0.55 * (1.0 - ph / 0.12))));
                    g.fillRect (px - 14.f, 0.f, 28.f, (float) getHeight());
                }
            }
            g.setColour (Pal::head.withAlpha (0.14f));
            g.fillRect (px - 3.f, (float) rulerH, 6.f, (float) (getHeight() - rulerH));
            g.setColour (Pal::head);
            g.fillRect (px - 0.5f, 0.f, 1.f, (float) getHeight());
            g.fillRoundedRectangle (px - 5.f, 1.f, 10.f, 12.f, 3.f);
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

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const auto h = hitTest (e.getPosition());
        if (h.id < 0) return;
        select (h.track, h.id);
        audition();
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
        if (k == juce::KeyPress::spaceKey) { togglePlay(); return true; }
        if (k == juce::KeyPress::homeKey) { seekTo (0.0); return true; }
        return false;
    }

private:
    static constexpr int headerW = 124, rulerH = 30;
    struct Range { double a = 0.0, b = 0.0; };
    struct Hit { std::shared_ptr<TrackState> track; int id = -1, part = 0; };
    struct Job { std::vector<Range> q; size_t i = 0; double back = 0.0; juce::uint32 startMs = 0, deadline = 0; bool ran = false; };

    std::shared_ptr<TrackState> ownTrack, dragTrack;
    // seçim ve görünüm track'te durur: editör kapanıp açılınca korunur
    std::weak_ptr<TrackState>& selTrack = ownTrack->ui.selTrack;
    int& selId = ownTrack->ui.selId;
    double& viewStart = ownTrack->ui.viewStart;
    double& pps = ownTrack->ui.pps;
    int dragId = -1, dragMode = 0, panX0 = 0, tick = 0;   // dragMode: 1 gövde, 2 sol, 3 sağ
    bool panning = false, scrubbing = false, emptyClick = false, pendingValid = false, jobOn = false, aud = false, clkValid = false;
    double pendingT = 0.0, pendingSnap = 0.0, dragT0 = 0, origStart = 0, origLen = 0, panView0 = 0;
    double clock = 0.0, clkOff = 0.0, clkWall = 0.0, clkPt = 0.0;
    juce::uint32 lastScrubMs = 0, lastEditMs = 0, audStart = 0, cool = 0;
    Job job;
    std::map<int, juce::int64> tried;   // otomatik taramada aynı efekt durumunu bir kereden fazla deneme

    void noSeek() { if (onNoSeekOutput) onNoSeekOutput(); }
    void touch() { lastEditMs = juce::Time::getMillisecondCounter(); repaint(); }

    void rawSeek (double t)
    {
        t = juce::jmax (0.0, t);
        pendingT = t; pendingValid = true; pendingSnap = ownTrack->playTime.load();
        if (! HostSeek::get().locate (t)) noSeek();
    }

    std::vector<std::shared_ptr<TrackState>> visibleTracks()
    {
        auto all = Registry::get().list();
        if (all.empty()) all.push_back (ownTrack);
        return all;
    }

    int laneHeight (int n) const { return juce::jlimit (64, 320, (getHeight() - rulerH) / juce::jmax (1, n)); }
    double timeToX (double t) const { return headerW + (t - viewStart) * pps; }
    double xToTime (double x) const { return viewStart + (x - headerW) / pps; }

    //==============================================================
    // Kaynak taraması

    std::vector<Range> missingRanges (const Effect* only)
    {
        std::vector<Range> v;
        for (auto& t : Registry::get().list())
            for (auto& e : *t->getEffects())
            {
                const double n = srcSeconds (e, effBpm (t->hostBpm));
                if (n <= 0.0) continue;
                const juce::int64 stamp = (juce::int64) std::llround (e.start * 1000.0) * 100003 + (juce::int64) std::llround (n * 1000.0);
                if (only != nullptr ? e.id != only->id : (t->capturedSec (e.start, e.start + n) || tried[e.id] == stamp)) continue;
                tried[e.id] = stamp;
                v.push_back ({ juce::jmax (0.0, e.start - 0.25), e.start + n + 0.1 });   // host'un yerleşmesi için payla
            }
        std::sort (v.begin(), v.end(), [] (const Range& x, const Range& y) { return x.a < y.a; });
        std::vector<Range> m;
        for (auto& r : v)
        {
            if (! m.empty() && r.a - m.back().b < 2.0) m.back().b = juce::jmax (m.back().b, r.b);
            else m.push_back (r);
        }
        return m;
    }

    void runJob (std::vector<Range> q)
    {
        if (q.empty() || jobOn) return;
        if (! HostSeek::get().isOpen()) { noSeek(); return; }
        aud = false;
        job = {};
        job.q = std::move (q);
        job.back = ownTrack->isPlaying() ? shownTime() : (pendingValid ? pendingT : ownTrack->playTime.load());
        jobOn = true;
        beginRange();
    }

    void beginRange()
    {
        const auto& r = job.q[job.i];
        const auto now = juce::Time::getMillisecondCounter();
        job.ran = false; job.startMs = now;
        job.deadline = now + (juce::uint32) ((r.b - r.a + 5.0) * 1000.0);
        gSilentUntil = now + 2000;
        rawSeek (r.a);
        HostSeek::get().play();
    }

    void stepJob (juce::uint32 now)
    {
        gSilentUntil = now + 1500;
        const auto& r = job.q[job.i];
        const double pt = ownTrack->playTime.load();
        const bool pl = ownTrack->isPlaying();
        if (pl && pt >= r.a - 0.1 && pt < r.b) job.ran = true;
        const bool done = job.ran && pt >= r.b, userStop = job.ran && ! pl && now - job.startMs > 800;
        if (! done && ! userStop && now <= job.deadline) return;

        HostSeek::get().stop();
        if (userStop) { jobOn = false; gSilentUntil = 0; return; }   // kullanıcı durdurdu: konumuna dokunma
        if (++job.i < job.q.size()) { beginRange(); return; }
        jobOn = false;
        gSilentUntil = 0;
        rawSeek (job.back);
    }

    void autoPrime (juce::uint32 now)
    {
        if (! Settings::get().autoPrime || ownTrack->isPlaying() || isMouseButtonDownAnywhere()
            || now - lastEditMs < 700 || ! HostSeek::get().isOpen()) return;
        runJob (missingRanges (nullptr));
    }

    // Seçili efektin dinleme / döngü aralığı
    bool auditionRange (Range& r)
    {
        std::shared_ptr<TrackState> t; Effect e;
        if (! getSelected (t, e)) return false;
        r.a = juce::jmax (0.0, e.start - leadSeconds (e, effBpm (t->hostBpm)) - 0.6);
        r.b = e.start + juce::jmin (e.length, 1.0) + 0.8;
        return true;
    }

    void stepLoop (juce::uint32 now)
    {
        if (! loopOn && ! aud) return;
        if (! ownTrack->isPlaying()) { if (aud && now - audStart > 1500) aud = false; return; }
        Range r;
        if (now < cool || ! auditionRange (r)) return;
        const double pt = ownTrack->playTime.load();
        if (pt < r.b - 0.04 || pt > r.b + 1.0) return;
        cool = now + 500;
        if (loopOn) rawSeek (r.a);
        else { HostSeek::get().stop(); aud = false; }
    }

    // İmleç saati: host'un işlediği konum (blok başı) gerçek zamanda ileri sarılır, jitter alt zarfla bastırılır,
    // sonra ses cihazı gecikmesi (Senkron ayarı) kadar geri çekilir. Böylece çizgi duyulan sesle aynı yerde olur.
    void updateClock()
    {
        const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
        if (ownTrack->isPlaying())
        {
            const double pt = ownTrack->playTime.load(), o = pt - ownTrack->playWall.load();
            if (! clkValid || std::abs ((pt - clkPt) - (now - clkWall)) > 0.35) clkOff = o;   // başlangıç / seek: yeniden kilitle
            else clkOff = juce::jmin (o, clkOff + 0.03 * (now - clkWall));                      // host önden işlediğinde ileri sıçramayı yutar
            clkValid = true; clkPt = pt; clkWall = now;
            clock = juce::jmax (0.0, now + clkOff - Settings::get().syncMs.load() * 0.001);
        }
        else clkValid = false;
    }

    void timerCallback() override
    {
        const auto now = juce::Time::getMillisecondCounter();
        updateClock();
        if (jobOn) stepJob (now);
        else
        {
            stepLoop (now);
            if (++tick % 8 == 0) autoPrime (now);
        }
        if (pendingValid && ! scrubbing && ownTrack->playTime.load() != pendingSnap) pendingValid = false;   // host hareket etti

        const bool moving = ownTrack->isPlaying();
        if (moving && ! panning && dragMode == 0)
        {
            const double ph = shownTime(), vis = (getWidth() - headerW) / pps;
            if (ph > viewStart + vis * 0.95 || ph < viewStart) viewStart = juce::jmax (0.0, ph - vis * 0.1);
        }
        if (moving || jobOn || pendingValid || tick % 8 == 0) repaint();
    }

    //==============================================================
    // Çizim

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
        const float rh = (float) (lh - 14) / (float) juce::jmax (1, rows);
        const float x1 = (float) timeToX (e.start), x2 = (float) timeToX (e.start + e.length);
        return { x1, (float) laneY + 7.f + rh * (float) row, juce::jmax (4.f, x2 - x1), rh - 3.f };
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
            m.addItem (3, TR ("Dinle"));
            m.addItem (1, TR ("Çoğalt"));
            m.addItem (2, TR ("Sil"));
        }
        juce::Component::SafePointer<TimelineComponent> safe (this);
        auto track = h.track; const int id = h.id;
        m.showMenuAsync (juce::PopupMenu::Options(), [safe, track, id, t] (int r)
        {
            if (safe == nullptr || r == 0) return;
            if (r >= 10) safe->addEffect (track, r - 10, t);
            else
            {
                safe->select (track, id);
                if (r == 1) safe->duplicateSelected(); else if (r == 2) safe->deleteSelected(); else safe->audition();
            }
        });
    }

    double rulerStep() const
    {
        static const double steps[] = { 0.05, 0.1, 0.25, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600 };
        for (double s : steps) if (s * pps >= 80.0) return s;
        return 600.0;
    }

    void drawRuler (juce::Graphics& g)
    {
        g.setColour (Pal::panel);
        g.fillRect (0, 0, getWidth(), rulerH);
        g.setColour (Pal::line);
        g.drawHorizontalLine (rulerH - 1, 0.f, (float) getWidth());

        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (headerW, 0, getWidth() - headerW, rulerH);

        const double step = rulerStep();
        g.setFont (monoFont (10.5f));
        for (double t = std::floor (viewStart / step) * step; timeToX (t) < getWidth(); t += step)
        {
            const int x = (int) timeToX (t);
            g.setColour (Pal::faint);
            g.drawVerticalLine (x, (float) rulerH - 9.f, (float) rulerH - 1.f);
            for (int k = 1; k < 4; ++k)
            {
                g.setColour (Pal::line.brighter (0.3f));
                g.drawVerticalLine ((int) timeToX (t + step * k / 4.0), (float) rulerH - 4.f, (float) rulerH - 1.f);
            }
            g.setColour (Pal::dim);
            if (x >= headerW) g.drawText (formatTime (t, step), x + 5, 4, 70, 14, juce::Justification::left, false);
        }
    }

public:
    static juce::String formatTime (double t, double step = 1.0)
    {
        t = juce::jmax (0.0, t);
        const int dec = step >= 1.0 ? 0 : step >= 0.1 ? 1 : 2;
        const int m = (int) (t / 60.0);
        const double s = t - m * 60.0;
        return juce::String (m) + ":" + juce::String::formatted (dec == 0 ? "%02.0f" : dec == 1 ? "%04.1f" : "%05.2f", s);
    }

private:
    // Pikselden piksele tepe değerleri: 5 ms'lik dilimlerden
    void drawWave (juce::Graphics& g, const TrackState& tr, juce::Rectangle<int> r, juce::Colour col)
    {
        const float mid = (float) r.getCentreY(), half = (float) r.getHeight() * 0.5f - 12.f;
        const int w = r.getWidth();
        std::vector<float> a ((size_t) w, -1.f);
        bool any = false;
        for (int i = 0; i < w; ++i)
        {
            const int b0 = (int) std::floor (xToTime (r.getX() + i) * TrackState::kPerSec);
            const int b1 = juce::jmax (b0, (int) std::floor (xToTime (r.getX() + i + 1) * TrackState::kPerSec));
            float pk = -1.f;
            for (int b = juce::jmax (0, b0); b <= b1 && b < TrackState::kBuckets; ++b)
                pk = juce::jmax (pk, tr.peaks[(size_t) b].load (std::memory_order_relaxed));
            if (pk < 0.f) continue;
            a[(size_t) i] = juce::jmax (0.7f, juce::jmin (1.f, std::sqrt (pk)) * half);
            any = true;
        }
        if (! any)
        {
            g.setColour (Pal::faint);
            g.setFont (uiFont (12.f));
            g.drawText (TR ("Henüz ses yok — oynat ya da üstteki “Tara”ya bas"), r.withTrimmedLeft (0), juce::Justification::centred);
            return;
        }
        juce::Path p;
        auto emit = [&] (int s, int e)
        {
            p.startNewSubPath ((float) (r.getX() + s), mid - a[(size_t) s]);
            for (int i = s + 1; i <= e; ++i) p.lineTo ((float) (r.getX() + i), mid - a[(size_t) i]);
            for (int i = e; i >= s; --i) p.lineTo ((float) (r.getX() + i + 1), mid + a[(size_t) i]);
            p.closeSubPath();
        };
        int s = -1;
        for (int i = 0; i < w; ++i)
        {
            if (a[(size_t) i] >= 0.f) { if (s < 0) s = i; }
            else if (s >= 0) { emit (s, i - 1); s = -1; }
        }
        if (s >= 0) emit (s, w - 1);

        juce::ColourGradient gr (col.withAlpha (0.95f), 0.f, mid - half, col.withAlpha (0.95f), 0.f, mid + half, false);
        gr.addColour (0.5, col.withAlpha (0.45f));
        g.setGradientFill (gr);
        g.fillPath (p);
    }

    void drawLane (juce::Graphics& g, const std::shared_ptr<TrackState>& tr, juce::Rectangle<int> r, int index)
    {
        auto head = r.removeFromLeft (headerW);
        const bool own = tr == ownTrack;

        g.setColour (Pal::panel);
        g.fillRect (head);
        g.setColour (Pal::line);
        g.drawVerticalLine (head.getRight() - 1, (float) head.getY(), (float) head.getBottom());
        g.setColour (own ? Pal::wave : Pal::faint);
        g.fillEllipse ((float) head.getX() + 14.f, (float) head.getY() + 16.f, 7.f, 7.f);
        g.setColour (own ? Pal::text : Pal::dim);
        g.setFont (uiFont (13.f, true));
        g.drawText (tr->name, head.getX() + 28, head.getY() + 10, head.getWidth() - 34, 19, juce::Justification::left, true);
        if (own)
        {
            g.setColour (Pal::dim);
            g.setFont (uiFont (10.5f));
            g.drawText (TR ("bu pencere"), head.getX() + 28, head.getY() + 28, head.getWidth() - 34, 14, juce::Justification::left, false);
        }

        g.setColour (index % 2 ? Pal::lane.brighter (0.015f) : Pal::lane);
        g.fillRect (r);
        g.setColour (Pal::line);
        g.drawHorizontalLine (r.getBottom() - 1, 0.f, (float) getWidth());

        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (r);

        const double step = rulerStep();
        g.setColour (juce::Colours::white.withAlpha (0.035f));
        for (double t = std::floor (viewStart / step) * step; timeToX (t) < getWidth(); t += step)
            g.drawVerticalLine ((int) timeToX (t), (float) r.getY(), (float) r.getBottom());
        g.setColour (juce::Colours::white.withAlpha (0.05f));
        g.drawHorizontalLine (r.getCentreY(), (float) r.getX(), (float) r.getRight());

        drawWave (g, *tr, r, own ? Pal::wave : Pal::faint.brighter (0.4f));

        // efektler
        auto fx = tr->getEffects();
        std::vector<int> rowOf;
        const int rows = layoutRows (*fx, rowOf);
        const double bpm = effBpm (tr->hostBpm);
        for (size_t i = 0; i < fx->size(); ++i)
        {
            const auto& e = (*fx)[i];
            const auto col = juce::Colour (fxInfo (e.type).colour);
            const auto b = bubbleRect (e, r.getY(), r.getHeight(), rowOf[i], rows);
            const bool sel = e.id == selId && tr == selTrack.lock();
            const bool needs = e.type == ReverseReverb || e.type == Stutter;
            const bool ready = ! needs || tr->isReady (e.id);

            if (e.type == ReverseReverb)   // swell bölgesi (efektten önce)
            {
                const float gx = (float) timeToX (e.start - leadSeconds (e, bpm));
                g.setGradientFill (juce::ColourGradient (col.withAlpha (0.f), gx, 0.f, col.withAlpha (ready ? 0.34f : 0.10f), b.getX(), 0.f, false));
                g.fillRoundedRectangle (gx, b.getY(), b.getX() - gx + 6.f, b.getHeight(), 6.f);
            }
            else if (e.type == Stutter)   // vokal girmeden önceki tekrarlar: nota ızgarasına oturan dilimler
            {
                const double slice = stutterSlice (e.div, bpm), seg = srcSeconds (e, bpm);
                const int reps = stutterReps (e, bpm);
                g.setColour (col.withAlpha (ready ? 0.34f : 0.10f));
                for (int k = 0; k < reps; ++k)
                {
                    const double t0 = e.start - (reps - k) * slice;
                    const float x1 = (float) timeToX (t0), x2 = (float) timeToX (t0 + seg);
                    g.fillRoundedRectangle (x1, b.getY(), juce::jmax (1.5f, x2 - x1), b.getHeight(), 3.f);
                }
            }

            if (sel)
            {
                g.setColour (col.withAlpha (0.22f));
                g.fillRoundedRectangle (b.expanded (3.f), 10.f);
            }
            g.setColour (col.withAlpha (sel ? 0.30f : 0.18f));
            g.fillRoundedRectangle (b, 8.f);
            g.setColour (sel ? juce::Colours::white : col.withAlpha (ready ? 0.85f : 0.45f));
            g.drawRoundedRectangle (b.reduced (0.5f), 8.f, sel ? 1.6f : 1.f);

            if (b.getWidth() > 46.f)
            {
                juce::String label = TR (fxInfo (e.type).name);
                if (e.type == Stutter) label << "  " << noteDef (e.div).name << " ×" << stutterReps (e, bpm);
                if (! ready) label << TR ("  · hazır değil");
                g.setColour (juce::Colours::white.withAlpha (ready ? 0.95f : 0.6f));
                g.setFont (uiFont (11.5f, true));
                g.drawText (label, b.reduced (9.f, 0.f).withHeight (juce::jmin (22.f, b.getHeight())).toNearestInt(), juce::Justification::centredLeft, true);
            }
            if (sel)   // yeniden boyutlandırma tutamaçları
            {
                g.setColour (juce::Colours::white);
                g.fillRoundedRectangle (b.getX() + 3.f, b.getCentreY() - 8.f, 2.5f, 16.f, 1.2f);
                g.fillRoundedRectangle (b.getRight() - 5.5f, b.getCentreY() - 8.f, 2.5f, 16.f, 1.2f);
            }
        }
    }
};
