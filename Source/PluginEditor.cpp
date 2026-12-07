#include "PluginEditor.h"
#include <BinaryData.h>
#include <algorithm>

#if JUCE_WINDOWS
void spaceHookAdd (MadenciEditor&);
void spaceHookRemove (MadenciEditor&);
#else
inline void spaceHookAdd (MadenciEditor&) {}
inline void spaceHookRemove (MadenciEditor&) {}
void MadenciEditor::applyNativeFullscreen() {}
#endif

// Otomasyon: efekt sesinin başından sonuna 64 noktalı eğri, her kontrol için (ki = FxCard::k indeksi, bkz. curveOf). Fareyle çiz, çift tık = sıfırla.
// Orta çizgi = kontrolün ayarlı değeri, yukarı = üst sınır, aşağı = alt sınır (Pan'da yukarı = sol).
struct AutoEditor : juce::Component, private juce::Timer
{
    std::shared_ptr<TrackState> st;
    int id;
    int ki;     // kontrol indeksi
    int sub;    // -1 ana efekt, >= 0 alt efekt
    bool isPan;
    juce::Colour col;
    juce::String title, topTxt, botTxt;
    float v[kPanN] = {};
    int last = -1;
    bool big = false, notchHot = false;
    double lastU = -2.0;
    std::function<double()> playU;                  // efekt penceresinde oynatma konumu 0..1 (pencere dışında < 0)
    std::function<void (const float*)> onToggle;    // çentik: küçük <-> büyük (güncel eğriyi taşır)

    AutoEditor (std::shared_ptr<TrackState> s, const Effect& e, int k, int sb, juce::String ttl, juce::String top, juce::String bot)
        : st (std::move (s)), id (e.id), ki (k), sub (sb), isPan (k == 4), col (fxInfo ((sb >= 0 ? e.subs[(size_t) sb] : e).type).colour),
          title (std::move (ttl)), topTxt (std::move (top)), botTxt (std::move (bot))
    {
        std::copy (curveOf (sb >= 0 ? e.subs[(size_t) sb] : e, k), curveOf (sb >= 0 ? e.subs[(size_t) sb] : e, k) + kPanN, v);
        setSize (360, 200);
        startTimerHz (30);
    }

    juce::Rectangle<float> notch() const { return { getWidth() * 0.5f - 17.f, 0.f, 34.f, 10.f }; }
    void timerCallback() override { const double u = playU ? playU() : -1.0; if (u != lastU) { lastU = u; repaint(); } }
    void mouseMove (const juce::MouseEvent& e) override { const bool h = notch().expanded (6.f, 4.f).contains (e.position); if (h != notchHot) { notchHot = h; repaint(); } }
    void mouseExit (const juce::MouseEvent&) override { if (notchHot) { notchHot = false; repaint(); } }

    float sgn() const { return isPan ? -1.f : 1.f; }   // pan'da yukarı = sol (-1)
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().withTrimmedTop (34.f).reduced (16.f, 12.f); }
    float yOf (float val) const { const auto r = plot(); return r.getCentreY() - sgn() * val * r.getHeight() * 0.5f; }

    void paint (juce::Graphics& g) override
    {
        const auto r = plot();
        g.setColour (notchHot ? Pal::text : Pal::dim.withAlpha (0.6f));   // çentik: tıkla = büyüt / küçült
        g.fillRoundedRectangle (notch(), 4.f);
        g.setColour (Pal::card);
        { const auto n = notch(); const float cx = n.getCentreX(), cy = n.getCentreY() + (big ? -1.f : 1.f), d = big ? 2.5f : -2.5f;
          juce::Path ch; ch.startNewSubPath (cx - 5.f, cy + d); ch.lineTo (cx, cy - d); ch.lineTo (cx + 5.f, cy + d);
          g.strokePath (ch, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded)); }
        g.setColour (Pal::text);
        g.setFont (uiFont (14.f, true).withExtraKerningFactor (0.12f));
        g.drawText (title, 16, 8, 170, 22, juce::Justification::centredLeft, false);
        g.setColour (Pal::dim);
        g.setFont (uiFont (11.f));
        g.drawText (TR ("Çiz · çift tık = sıfırla"), getLocalBounds().withTrimmedRight (16).withHeight (30), juce::Justification::centredRight, false);

        g.setColour (Pal::field);
        g.fillRoundedRectangle (r, 10.f);
        g.setColour (juce::Colours::white.withAlpha (0.12f));
        g.drawHorizontalLine ((int) r.getCentreY(), r.getX(), r.getRight());
        g.setColour (Pal::dim);
        g.setFont (uiFont (10.f, true));
        g.drawText (topTxt, r.reduced (8.f, 4.f).toNearestInt(), juce::Justification::topLeft, false);
        g.drawText (botTxt, r.reduced (8.f, 4.f).toNearestInt(), juce::Justification::bottomLeft, false);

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

        if (lastU >= 0.0)   // timeline çizgisi: dinlerken efektin neresinde olduğumuz
        {
            const float x = r.getX() + r.getWidth() * (float) juce::jlimit (0.0, 1.0, lastU);
            g.setColour (juce::Colours::white.withAlpha (0.9f));
            g.fillRect (x - 0.75f, r.getY(), 1.5f, r.getHeight());
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (notch().expanded (6.f, 4.f).contains (e.position))
        {
            // pencere kendi tıklamasında silinmesin: kapatma + yeniden açma bir sonraki turda
            last = -1;
            auto box = juce::Component::SafePointer<juce::CallOutBox> (findParentComponentOfClass<juce::CallOutBox>());
            auto cb = onToggle; std::vector<float> cur (v, v + kPanN);
            juce::MessageManager::callAsync ([box, cb, cur] { if (box != nullptr) box->exitModalState (0); if (cb) cb (cur.data()); });
            return;
        }
        FxHistory::get().beginGesture(); last = -1; draw (e.position, e.mods.isShiftDown());   // çizim = tek Undo işlemi
    }   // çizim = tek Undo işlemi
    void mouseDrag (const juce::MouseEvent& e) override { if (last >= 0) draw (e.position, e.mods.isShiftDown()); }
    void mouseUp (const juce::MouseEvent&) override { if (last < 0) return; if (auto* h = FxHistory::peek()) h->endGesture(); last = -1; }
    void mouseDoubleClick (const juce::MouseEvent&) override { std::fill (std::begin (v), std::end (v), 0.f); push(); }

    void draw (juce::Point<float> p, bool smooth = false)
    {
        const auto r = plot();
        const int i = juce::jlimit (0, kPanN - 1, juce::roundToInt ((p.x - r.getX()) / r.getWidth() * (float) (kPanN - 1)));
        if (smooth)   // Shift + sol tık sürükle: fırçanın geçtiği yerde çizgiyi yumuşat (ağırlıklı ortalama; üstünden tekrar geçtikçe artar)
        {
            const int a = last < 0 ? i : last, lo = juce::jmax (0, juce::jmin (a, i) - 3), hi = juce::jmin (kPanN - 1, juce::jmax (a, i) + 3);
            float src[kPanN]; std::copy (std::begin (v), std::end (v), src);
            for (int k = lo; k <= hi; ++k)
            {
                float sum = 0.f, wsum = 0.f;
                for (int j = juce::jmax (0, k - 3); j <= juce::jmin (kPanN - 1, k + 3); ++j) { const float w = (float) (4 - std::abs (j - k)); sum += src[j] * w; wsum += w; }
                v[k] = sum / wsum;
            }
            last = i;
            push();
            return;
        }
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
        editEffect (st, id, [this] (Effect& f)
        {
            if (sub >= (int) f.subs.size()) return;
            std::copy (std::begin (v), std::end (v), curveOf (sub >= 0 ? f.subs[(size_t) sub] : f, ki));
        });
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
    loopBtn.icon = Icon::loop();  loopBtn.setTooltip (TR ("Seçili alanı (yoksa seçili efekti) döngüye al"));
    loopBtn.setClickingTogglesState (true);
    prevBtn.onClick = [this] { timeline.seekTo (0.0); };
    playBtn.onClick = [this] { timeline.togglePlay(); };
    loopBtn.onClick = [this] { timeline.loopOn = loopBtn.getToggleState(); };
    undoBtn.icon = Icon::undo();  undoBtn.setTooltip (TR ("Geri al (Ctrl+Z)"));
    redoBtn.icon = Icon::redo();  redoBtn.setTooltip (TR ("İleri al (Ctrl+Y / Ctrl+Shift+Z)"));
    undoBtn.onClick = [this] { stepHistory (false); };
    redoBtn.onClick = [this] { stepHistory (true); };
    fullBtn.icon = Icon::fullscreen (false);
    fullBtn.setTooltip (TR ("Tam ekran (F11 / F). Çıkış: Esc"));
    fullBtn.onClick = [this] { toggleFullscreen(); };
    for (auto* b : { &prevBtn, &playBtn, &loopBtn, &undoBtn, &redoBtn, &fullBtn }) addAndMakeVisible (b);

    // Boşluk her zaman transport'a gitsin: düğmeler odağı (ve Boşluk'la "tıklanmayı") kapmasın, odak editörde / timeline'da kalsın
    setWantsKeyboardFocus (true);
    for (auto* b : std::initializer_list<juce::Button*> { &prevBtn, &playBtn, &loopBtn, &undoBtn, &redoBtn, &fullBtn, &scanBtn }) b->setWantsKeyboardFocus (false);
    spaceHookAdd (*this);

    timeLabel.setFont (monoFont (16.f));
    timeLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (timeLabel);

    colourBtn.setTooltip (TR ("Track renkleri (DAW'daki renkler). Sol tık: aç / kapat, sağ tık: Kapalı / Tam / Kısmi"));
    colourBtn.on = Settings::get().colourMode.load() != 0;
    colourBtn.onLeft = [this] { setColourMode (Settings::get().colourMode.load() != 0 ? 0 : lastColourOn); };
    colourBtn.onRight = [this, safeThis = juce::Component::SafePointer<MadenciEditor> (this)]
    {
        juce::PopupMenu m;
        const int cur = Settings::get().colourMode.load();
        m.addItem (1, TR ("Kapalı"), true, cur == 0);
        m.addItem (2, TR ("Tam"), true, cur == 1);
        m.addItem (3, TR ("Kısmi"), true, cur == 2);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&colourBtn), [safeThis] (int r)
        {
            if (safeThis != nullptr && r > 0) safeThis->setColourMode (r - 1);
        });
    };
    addAndMakeVisible (colourBtn);

    gpuBtn.setTooltip (TR ("Çizim: GPU (OpenGL) / CPU. GPU başlatılamazsa otomatik CPU'ya döner"));
    perfBtn.setTooltip (TR ("FPS ve çizim süresi sayacı (F3)"));
    for (auto* b : { &gpuBtn, &perfBtn }) { b->setWantsKeyboardFocus (false); addAndMakeVisible (b); }
    gpuBtn.onClick = [this] { Settings::get().gpu = ! gpuOn; Settings::get().save(); setGpu (Settings::get().gpu.load()); };
    perfBtn.onClick = [this] { setPerf (! Settings::get().perf.load()); };
    setPerf (Settings::get().perf.load());
    styleToggle (gpuBtn, false);

    scanBtn.setButtonText (TR ("Tara"));
    scanBtn.setTooltip (TR ("Bilinen tüm aralığı + görünen aralığı vokal duyulmadan baştan tarar; değişen / silinen yerlerin waveform'u güncellenir"));
    scanBtn.getProperties().set ("primary", true);
    scanBtn.onClick = [this] { if (timeline.busy()) timeline.cancelJob(); else timeline.scanView(); };
    addAndMakeVisible (scanBtn);

    // efekt kontrolleri (sağdan kayan kartlar)
    timeline.addChildComponent (panel);   // timeline'ın içinde: sağ tık menüsü (Pop) açılırken en öne gelir, panelin üstüne binmez
    panel.onClose = [self = juce::Component::SafePointer<MadenciEditor> (this)] (int ci)   // MSVC: iç lambda'da 'this' dış lambda sayılıyordu
    {
        juce::MessageManager::callAsync ([self, ci] { if (self != nullptr) self->removeCard (ci); });   // kart kendi tıklamasında silinmesin
    };

    for (auto* l : { &status, &timeLabel }) addAndMakeVisible (l);
    status.setJustificationType (juce::Justification::centredRight);
    status.setFont (uiFont (12.f));

    timeline.onSelectionChanged = [this] { refreshPanel(); };
    timeline.onNoSeekOutput = [this] { showToast (TR ("loopMIDI portu bulunamadı. loopMIDI'yi başlatıp pencereyi yeniden aç.")); };
    seenRev = FxHistory::get().revision();
    refreshPanel();
    timerCallback();
    startTimerHz (30);   // otomasyon çalarken knob'larda akıcı yürüsün

    setSize (1120, 680);
    setResizable (true, true);
    setResizeLimits (980, 520, 7680, 4320);   // üst sınır tam ekran (8K'ya kadar) için geniş

    // GPU: MADENCI_NO_GPU ortam değişkeni ya da ayar kapalıysa hiç denenmez
    if (Settings::get().gpu.load() && juce::SystemStats::getEnvironmentVariable ("MADENCI_NO_GPU", {}).isEmpty())
        setGpu (true);
    else
        styleToggle (gpuBtn, false);
}

void MadenciEditor::styleToggle (juce::TextButton& b, bool on)
{
    b.getProperties().set ("primary", on);
    b.repaint();
}

void MadenciEditor::setGpu (bool on)
{
    if (on == gpuOn) return;
    gpuOn = on;
    if (on)
    {
        glWatch.ready = false;
        gpuSince = juce::Time::getMillisecondCounter();
        glCtx.setRenderer (&glWatch);
        glCtx.setContinuousRepainting (false);   // yalnızca repaint gelince çizer: boşta GPU / CPU kullanımı yok
        glCtx.setComponentPaintingEnabled (true);
        glCtx.setMultisamplingEnabled (false);
        glCtx.attachTo (*this);
    }
    else
    {
        glCtx.detach();
        glCtx.setRenderer (nullptr);
    }
    timeline.setGpuMode (on);
    styleToggle (gpuBtn, on);
    repaint();
}

void MadenciEditor::setPerf (bool on)
{
    Settings::get().perf = on;
    Settings::get().save();
    timeline.setShowPerf (on);
    styleToggle (perfBtn, on);
}

MadenciEditor::~MadenciEditor()
{
    if (fullscreen) { fullscreen = false; applyNativeFullscreen(); }   // host penceresi çerçevesiyle geri verilsin
    glCtx.detach();   // GL bağlamı, çocuk bileşenler yıkılmadan ve host penceresi kapanmadan önce kapanmalı
    glCtx.setRenderer (nullptr);
    spaceHookRemove (*this); stopTimer(); setLookAndFeel (nullptr);
}

bool MadenciEditor::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::spaceKey) return timeline.handleSpace();
    if (k == juce::KeyPress::F3Key) { setPerf (! Settings::get().perf.load()); return true; }   // metin kutusu Boşluk'u zaten kendi tüketir, buraya gelmez

    // Ctrl+Z geri al, Ctrl+Y / Ctrl+Shift+Z ileri al (macOS'ta Cmd). Yapılacak bir şey yoksa tuş tüketilmez, DAW'ın kendi Undo'su çalışır.
    const auto m = k.getModifiers();
    const int c = k.getKeyCode() < 256 ? (int) juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) k.getKeyCode()) : 0;
    if (k == juce::KeyPress::F11Key || (c == 'f' && ! m.isAnyModifierKeyDown())) { toggleFullscreen(); return true; }
    if (k == juce::KeyPress::escapeKey && fullscreen) { toggleFullscreen(); return true; }
    if (m.isCommandDown() && ! m.isAltDown())
    {
        if (c == 'z') return stepHistory (m.isShiftDown());
        if (c == 'y' && ! m.isShiftDown()) return stepHistory (true);
    }
    return false;
}

void MadenciEditor::toggleFullscreen()
{
    const auto& ds = juce::Desktop::getInstance().getDisplays();
    const auto* d = ds.getDisplayForRect (getScreenBounds());
    if (d == nullptr) d = ds.getPrimaryDisplay();
    if (d == nullptr) return;

    const bool go = ! fullscreen;
    if (go) { savedW = getWidth(); savedH = getHeight(); }
    fullscreen = go;
    fullBtn.icon = Icon::fullscreen (go);
    fullBtn.setToggleState (go, juce::dontSendNotification);
    fullBtn.repaint();

    applyNativeFullscreen();   // önce pencere (çerçeve + konum), sonra içerik boyutu; host bazen boyutu kendi ayarlar, o yüzden bir kez daha
    if (go) { const auto a = d->totalArea; setSize (a.getWidth(), a.getHeight()); }
    else setSize (savedW, savedH);
    juce::Timer::callAfterDelay (150, [safe = juce::Component::SafePointer<MadenciEditor> (this)] { if (safe != nullptr) safe->applyNativeFullscreen(); });
}

bool MadenciEditor::stepHistory (bool redo)
{
    auto& h = FxHistory::get();
    if (redo ? ! h.canRedo() : ! h.canUndo()) return false;
    if (juce::ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown()) return true;   // sürükleme sürerken geçmişe dokunma (tuşu yine de tüket)
    if (! (redo ? h.redo() : h.undo())) return false;
    seenRev = h.revision();
    timeline.historyApplied();
    return true;
}

void MadenciEditor::setColourMode (int m)
{
    if (m > 0) lastColourOn = m;
    Settings::get().colourMode = m;
    Settings::get().save();
    colourBtn.on = m != 0;
    colourBtn.repaint();
    timeline.repaint();
}

void MadenciEditor::showToast (const juce::String& m)
{
    toastText = m;
    toastUntil = juce::Time::getMillisecondCounter() + 6000;
}

// Otomasyon penceresi: küçük = knob'un yanında callout, büyük = plugin ekranının ortasında (çentikle geçiş)
static void showAutoEditor (std::shared_ptr<TrackState> t, const Effect& e, int ki, int sub, juce::String ttl, juce::String top, juce::String bot,
                            juce::Rectangle<int> target, juce::Component::SafePointer<juce::Component> ed, std::function<double()> playU, const float* curve, bool big)
{
    auto ae = std::make_unique<AutoEditor> (t, e, ki, sub, ttl, top, bot);
    if (curve != nullptr) std::copy (curve, curve + kPanN, ae->v);
    ae->playU = playU; ae->big = big;
    if (big && ed != nullptr) ae->setSize (juce::jlimit (520, 1000, (int) (ed->getWidth() * 0.7f)), juce::jlimit (300, 520, (int) (ed->getHeight() * 0.65f)));
    ae->onToggle = [=] (const float* cur) { showAutoEditor (t, e, ki, sub, ttl, top, bot, target, ed, playU, cur, ! big); };
    if (big && ed != nullptr)
    {
        auto& box = juce::CallOutBox::launchAsynchronously (std::move (ae), target, nullptr);
        box.setArrowSize (0.f);
        box.setCentrePosition (ed->getScreenBounds().getCentre());
    }
    else juce::CallOutBox::launchAsynchronously (std::move (ae), target, nullptr);
}

void MadenciEditor::openAuto (int ki, juce::Component& src, int sub)
{
    std::shared_ptr<TrackState> t; Effect e;
    if (! timeline.getSelected (t, e) || sub >= (int) e.subs.size()) return;
    const auto& x = sub >= 0 ? e.subs[(size_t) sub] : e;
    auto& kn = static_cast<Knob&> (src);
    auto val = [&kn] (double v) { return kn.text (v); };
    juce::String ttl = kn.name.toUpperCase(), top = val (kn.getMaximum()), bot = val (kn.getMinimum());
    if (ki == 4) { ttl = "PAN"; top = TR ("SOL"); bot = TR ("SAĞ"); }
    else if (ki == 6) { ttl = "DRY/WET"; top = "WET"; bot = "DRY"; }
    else if (ki < 3 && ki == fxInfo (x.type).n - 1) { ttl = TR ("SEVİYE"); top = TR ("YÜKSEK"); bot = TR ("SESSİZ"); }
    const int eid = e.id;
    juce::Component::SafePointer<MadenciEditor> sp (this);
    auto playU = [sp, eid, sub] () -> double
    {
        if (sp == nullptr) return -1.0;
        std::shared_ptr<TrackState> ts; Effect fx;
        if (! sp->timeline.getSelected (ts, fx) || fx.id != eid || sub >= (int) fx.subs.size()) return -1.0;
        const double bpm = effBpm (ts->hostBpm), now = sp->timeline.shownTime();
        double a, b;
        if (sub >= 0) modWindowSub (fx, sub, bpm, a, b); else modWindow (fx, fx.start, fx.length, bpm, a, b);
        return now < a || now > b ? -1.0 : b > a ? (now - a) / (b - a) : 0.0;
    };
    showAutoEditor (t, e, ki, sub, ttl, top, bot, src.getScreenBounds(), sp.getComponent(), playU, nullptr, false);
}

void MadenciEditor::editCard (int ci, const std::function<void (Effect&)>& fn)
{
    std::shared_ptr<TrackState> t; Effect e;
    if (ci < 0 || ci >= (int) cardMap.size() || ! timeline.getSelected (t, e)) return;
    const int kind = cardMap[(size_t) ci];
    timeline.modify (t, e.id, [kind, fn] (Effect& f)
    {
        if (kind < 0) fn (f);   // ana efekt ya da FAN katmanı (FAN alanları ana efektte durur)
        else if (kind < (int) f.subs.size()) fn (f.subs[(size_t) kind]);
    });
}

void MadenciEditor::removeCard (int ci)
{
    if (ci < 0 || ci >= (int) cardMap.size() || cardMap[(size_t) ci] == -1) return;   // ana efektin çarpısı yok
    const int kind = cardMap[(size_t) ci];
    if (kind == -2) editCard (ci, [] (Effect& f) { f.fan = false; });
    else
    {
        std::shared_ptr<TrackState> t; Effect e;
        if (timeline.getSelected (t, e) && kind < (int) e.subs.size())
            timeline.modify (t, e.id, [kind] (Effect& f) { if (kind < (int) f.subs.size()) f.subs.erase (f.subs.begin() + kind); });
    }
    refreshPanel();
}

// Kartın knob / çip geri çağrıları: kartın hangi efekte baktığı editCard'da, çağrı anında bulunur (kart sırası değişse de doğru efekt)
void MadenciEditor::bindCard (int ci)
{
    auto& c = *panel.cards[(size_t) ci];
    auto bind = [this, ci, &c] (int ki, std::function<void (Effect&, float)> fn)
    {
        c.k[ki].onValueChange = [this, ci, ki, fn]
        {
            const float v = (float) panel.cards[(size_t) ci]->k[ki].getValue();
            editCard (ci, [fn, v] (Effect& f) { fn (f, v); });
        };
    };
    for (int i = 0; i < 3; ++i) bind (i, [i] (Effect& f, float v) { setParam (f, i, v); });
    bind (3, [] (Effect& f, float v) { f.fanDepth = v; });
    bind (4, [] (Effect& f, float v) { f.panPos = v * 0.01f; });
    bind (5, [] (Effect& f, float v) { f.mode = juce::jlimit (0, 3, juce::roundToInt (v)); });
    bind (6, [] (Effect& f, float v) { f.wet = juce::jlimit (0.f, 1.f, v * 0.01f); });
    bind (7, [] (Effect& f, float v) { f.pingPong = v > 0.5f; });
    bind (8, [] (Effect& f, float v) { f.fanSmooth = v; });
    bind (9, [] (Effect& f, float v) { f.reverb = juce::jlimit (0.f, 1.f, v * 0.01f); });
    bind (10, [] (Effect& f, float v) { f.dark = v > 0.5f; });
    bind (11, [] (Effect& f, float v) { f.tail = juce::jlimit (0.f, 1.f, v * 0.01f); });
    bind (12, [] (Effect& f, float v) { f.rnd = juce::jlimit (0.f, 1.f, v * 0.01f); });
    bind (13, [] (Effect& f, float v) { f.scale = juce::jlimit (0, 23, juce::roundToInt (v)); f.scaleAuto = false; });
    c.notes.onPick = [this, ci] (int d) { editCard (ci, [d] (Effect& f) { f.div = d; }); };
    c.fanNotes.onPick = [this, ci] (int d) { editCard (ci, [d] (Effect& f) { f.fanDiv = d; }); };
    c.k[4].fmt = [] (double v)
    {
        const int a = juce::roundToInt (std::abs (v));
        return a == 0 ? juce::String ("C") : juce::String (v < 0 ? "L " : "R ") + juce::String (a) + "%";
    };
    c.k[13].fmt = [] (double v) { return scaleName (juce::roundToInt (v)); };
    c.k[7].fmt = [] (double v) { return TR (v > 0.5 ? "AÇIK" : "KAPALI"); };
    c.k[10].fmt = c.k[7].fmt;
    c.k[7].toggle = c.k[10].toggle = true;
    c.k[7].setScrollWheelEnabled (false);
    c.k[10].setScrollWheelEnabled (false);
    for (int i = 0; i < kNumNotes; ++i) { if (i < kNumBasicNotes) c.notes.items.add (noteDef (i).name); c.fanNotes.items.add (noteDef (i).name); }
    c.fanNotes.label = "FAN";
}

// Seçime göre kartlar ve görünen bölümleri; seçim yoksa kartlar (içeriğini koruyarak) çıkar
void MadenciEditor::refreshPanel()
{
    std::shared_ptr<TrackState> t; Effect e;
    if (! timeline.getSelected (t, e) || timeline.selectionCount() > 1) { shownId = -1; panel.slideOut(); return; }   // çoklu seçimde kartlar kapalı

    // kartlar: ana efekt, (FAN katmanı), EKLE ile eklenenler
    cardMap.clear();
    cardMap.push_back (-1);
    if (e.fan && e.type != Fan) cardMap.push_back (-2);
    for (int j = 0; j < (int) e.subs.size(); ++j) cardMap.push_back (j);
    const int n = (int) cardMap.size();
    const int before = (int) panel.cards.size();
    panel.resizeCards (n);
    for (int ci = before; ci < n; ++ci) bindCard (ci);
    if (e.id != shownId) panel.last = 0;          // başka efekt: ana efektin kartından başla
    else if (n > shownCount) panel.last = n - 1;  // yeni kart eklendi: öne gelsin
    shownId = e.id; shownCount = n;

    auto setup = [] (Knob& k, const ParamDef& d, juce::Colour col)
    {
        k.col = col;
        k.name = TR (d.name);
        k.icon = Icon::forParam (TR (d.name));
        k.setSkewFactor (1.0);
        k.setRange (d.mn, d.mx, d.step);
        k.setDoubleClickReturnValue (true, d.def);
        k.decimals = d.step >= 1.f ? 0 : d.step >= 0.1f ? 1 : 2;
        k.suffix = d.unit != nullptr ? TR (d.unit) : juce::String();
    };
    static const ParamDef panDef { "Pan", -100.f, 100.f, 0.f, 1.f };
    const auto fanCol = juce::Colour (fxInfo (Fan).colour);

    for (int ci = 0; ci < n; ++ci)
    {
        auto& c = *panel.cards[(size_t) ci];
        const int kind = cardMap[(size_t) ci];
        const bool fanCard = kind == -2;
        const Effect& x = kind >= 0 ? e.subs[(size_t) kind] : e;
        const auto& fi = fxInfo (x.type);
        const bool showFan = fanCard || x.type == Fan;   // Fan tipi efektin kendi FAN'ı kendi kartında
        c.accent = fanCard ? fanCol : juce::Colour (fi.colour);
        c.title.setText (fanCard ? juce::String ("FAN") : TR (fi.name) + (kind == -1 ? "   " + t->displayName() : juce::String()), juce::dontSendNotification);
        c.close.setVisible (kind != -1);
        c.levelIdx = fanCard ? -1 : fi.n - 1;
        for (int i = 0; i < 3; ++i)
        {
            c.k[i].setVisible (! fanCard && i < fi.n);
            if (! fanCard && i < fi.n) setup (c.k[i], fi.p[i], c.accent);
        }
        for (int ki = 0; ki < kNumKnobs; ++ki)   // her kontrole sağ tık = otomasyon
            c.k[ki].onRightClick = [this, ci, ki, kind] { openAuto (ki, panel.cards[(size_t) ci]->k[ki], kind); };
        c.k[3].setVisible (showFan);
        setup (c.k[3], kFanDepth, fanCol);
        c.k[4].setVisible (! fanCard);
        setup (c.k[4], panDef, c.accent);
        const bool harmCard = ! fanCard && x.type == Harmony;
        c.k[5].setVisible (! fanCard && (x.type == ReverseReverb || x.type == Phone || x.type == Burn || x.type == Vocoder));
        setup (c.k[5], kRevMode, c.accent);
        if (x.type == Burn) c.k[5].setRange (0.0, 1.0, 1.0);
        c.k[5].fmt = [t = x.type] (double v)
        {
            const int i = juce::roundToInt (v);
            return juce::String (t == Phone ? kPhoneModeNames[juce::jlimit (0, 3, i)] : t == Burn ? kBurnModeNames[juce::jlimit (0, 1, i)] : t == Vocoder ? kVocoderModeNames[juce::jlimit (0, 3, i)] : kRevModeNames[juce::jlimit (0, 3, i)]);
        };
        c.k[11].setVisible (! fanCard && x.type == ReverseReverb);
        setup (c.k[11], kTail, c.accent);
        c.k[12].setVisible (harmCard);
        setup (c.k[12], kRandom, c.accent);
        c.k[13].setVisible (harmCard || (! fanCard && x.type == Vocoder));
        setup (c.k[13], kScale, c.accent);
        c.k[6].setVisible (! fanCard);
        setup (c.k[6], kDryWet, c.accent);
        c.k[7].setVisible (! fanCard && x.type == Delay);
        setup (c.k[7], kPingPong, c.accent);
        c.k[8].setVisible (showFan);
        setup (c.k[8], kFanSmooth, fanCol);
        c.k[8].setSkewFactorFromMidPoint (40.0);
        c.k[9].setVisible (! fanCard && x.type == Stutter);
        setup (c.k[9], kReverb, c.accent);
        c.k[10].setVisible (! fanCard && x.type == Delay);
        setup (c.k[10], kDark, c.accent);
        c.notes.setVisible (! fanCard && (x.type == Stutter || x.type == Delay));
        c.notes.label = x.type == Delay ? TR ("SÜRE") : juce::String ("HIZ");
        c.notes.col = c.accent;
        c.fanNotes.setVisible (showFan);
        c.fanNotes.col = fanCol;
    }
    syncValues();
    panel.relayout();
    panel.slideIn();
}

// Çalarken knob'da gösterilecek otomasyon değeri: motorun kullandığıyla aynı pencere / eğri (bkz. modWindow). false: efekt şu an etkin değil.
// Önceden render edilen / efekt başında okunan kontroller (Oda, Mod, Tekrar, Reverb, Tape Stop) sabit noktadan okunur, motor da öyle.
static bool autoShown (const Effect& x, int ki, double start, double length, double bpm, double now, double& out, const Effect* par = nullptr, int si = -1)
{
    double a, b;
    if (par != nullptr) modWindowSub (*par, si, bpm, a, b);   // alt efekt: ana efektin ürettiği sesin penceresi
    else modWindow (x, start, length, bpm, a, b);
    if (now < a || now > b) return false;
    double u = b > a ? (now - a) / (b - a) : 0.0;
    if ((x.type == ReverseReverb && (ki == 0 || ki == 5 || ki == 11)) || (x.type == Stutter && (ki == 0 || ki == 9)) || (x.type == TapeStop && ki < 2)
        || (x.type == Harmony && (ki == 0 || ki == 1 || ki == 12 || ki == 13)) || (x.type == Vocoder && ki == 0))
        u = x.type == TapeStop && ki == 1 ? 1.0 : 0.0;
    if (ki == 4) out = juce::jlimit (-1.f, 1.f, curveAt (x.pan, u) + x.panPos) * 100.0;
    else if (ki == 6) out = wetGain (x.wc, x.wet, u) * 100.0;
    else if (ki < 3 && ki == fxInfo (x.type).n - 1) out = x.p[ki] * lvlGain (x.lvl, u);
    else out = autoKnob (x, ki, u) * (ki == 9 || ki == 11 || ki == 12 ? 100.0 : 1.0);
    return true;
}

// Dışarıdan değişen değerler (ör. timeline'da Tape Stop uzunluğunu sürüklemek) kartlarda da görünsün
void MadenciEditor::syncValues()
{
    std::shared_ptr<TrackState> t; Effect e;
    if (! timeline.getSelected (t, e)) return;
    const double now = timeline.shownTime(), bpm = effBpm (t->hostBpm);
    for (size_t ci = 0; ci < cardMap.size() && ci < panel.cards.size(); ++ci)
    {
        auto& c = *panel.cards[ci];
        const int kind = cardMap[ci];
        if (kind >= (int) e.subs.size()) continue;
        const Effect& x = kind >= 0 ? e.subs[(size_t) kind] : e;
        auto set = [&c] (int i, double v) { if (! c.k[(size_t) i].isMouseButtonDown()) c.k[(size_t) i].setValue (v, juce::dontSendNotification); };
        for (int i = 0; i < fxInfo (x.type).n; ++i) set (i, getParam (x, i));
        set (3, x.fanDepth);
        set (4, x.panPos * 100.f);
        set (5, x.mode);
        set (6, x.wet * 100.f);
        set (7, x.pingPong ? 1.0 : 0.0);
        set (8, x.fanSmooth);
        set (9, x.reverb * 100.f);
        set (10, x.dark ? 1.0 : 0.0);
        set (11, x.tail * 100.f);
        set (12, x.rnd * 100.f);
        set (13, x.scale);
        if (c.notes.sel != x.div) { c.notes.sel = x.div; c.notes.repaint(); }
        if (c.fanNotes.sel != x.fanDiv) { c.fanNotes.sel = x.fanDiv; c.fanNotes.repaint(); }

        // otomasyon: çalarken (duyulan konumda) eğrinin o anki değeri knob'da yürür; eğrisi olan knob'un köşesinde nokta
        for (int ki = 0; ki < kNumKnobs; ++ki)
        {
            double v = 0.0;
            const bool has = hasCurve (x, ki);
            const bool live = has && autoShown (x, ki, e.start, e.length, bpm, now, v, kind >= 0 ? &e : nullptr, kind);   // v önce dolsun: argüman sırası belirsiz
            c.k[(size_t) ki].setAuto (has, live, v);
        }
    }
}

void MadenciEditor::timerCallback()
{
    auto& hist = FxHistory::get();
    hist.flushStale();
    if (hist.revision() != seenRev) { seenRev = hist.revision(); timeline.historyApplied(); }   // başka bir instance'ın penceresinden yapılan undo / redo
    undoBtn.setEnabled (hist.canUndo());
    redoBtn.setEnabled (hist.canRedo());

    syncValues();

    const double t = timeline.shownTime();
    const int ts = (int) t;
    timeLabel.setText (juce::String (ts / 60) + ":" + juce::String::formatted ("%02d", ts % 60), juce::dontSendNotification);

    const bool pl = timeline.isPlayingNow();
    if (pl != wasPlaying) { wasPlaying = pl; playBtn.icon = pl ? Icon::stop() : Icon::play(); playBtn.repaint(); }

    const auto now = juce::Time::getMillisecondCounter();
    if (gpuOn)   // GL bağlamı kurulamadıysa (sürücü / host) kendiliğinden CPU çizimine dön
    {
        if (! isShowing() || glWatch.ready) gpuSince = now;
        else if (now - gpuSince > 3000)
        {
            setGpu (false);
            showToast (TR ("GPU çizimi başlatılamadı: CPU çizimine geçildi."));
        }
    }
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

    // logo: sadece yazı, gömülü LEVIBRUSH fontu
    static const juce::Typeface::Ptr tf = juce::Typeface::createSystemTypefaceFor (BinaryData::LEVIBRUSH_ttf, BinaryData::LEVIBRUSH_ttfSize);
    g.setFont (juce::Font (juce::FontOptions (tf).withHeight (26.f)).withExtraKerningFactor (0.12f));
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xffff5a4d), 18.f, 14.f, juce::Colour (0xffa80a14), 18.f, 42.f, false));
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
    undoBtn.setBounds (top.removeFromLeft (34));
    top.removeFromLeft (4);
    redoBtn.setBounds (top.removeFromLeft (34));
    top.removeFromLeft (12);
    timeLabel.setBounds (top.removeFromLeft (60));

    scanBtn.setBounds (top.removeFromRight (70));
    top.removeFromRight (6);
    fullBtn.setBounds (top.removeFromRight (34));
    top.removeFromRight (4);
    colourBtn.setBounds (top.removeFromRight (34));
    top.removeFromRight (4);
    perfBtn.setBounds (top.removeFromRight (42));
    top.removeFromRight (4);
    gpuBtn.setBounds (top.removeFromRight (42));

    status.setBounds (460, 11, juce::jmax (0, getWidth() - 460 - 16 - 70 - 6 - 34 - 4 - 34 - 4 - 42 - 4 - 42 - 8), 34);

    timeline.setBounds (a);
    panel.setArea (timeline.getLocalBounds());
}

#if JUCE_WINDOWS
// FL Studio, wrapper'da "plugin tuşları host'tan önce işlesin" kapalıyken Boşluk'u plugin penceresine hiç iletmeden kendi transport'una çevirir
// (DAW kendi konumundan oynatır). Thread düzeyinde WH_KEYBOARD kancası tuşu host'un mesaj işleyicilerinden ÖNCE görür:
// odak bizim penceredeyken Boşluk'u biz alıp yutarız, başka pencerede odak varsa dokunmayız.
// shortcut: host global (WH_KEYBOARD_LL) kanca kullanıyorsa onu geçemeyiz; o durumda wrapper'daki o seçenek açılmalı.
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace
{
    std::vector<MadenciEditor*> gHooked;   // sadece message thread (kanca da orada çalışır)
    HHOOK gHook = nullptr;
    int gHistKey = 0;   // kancanın yuttuğu Undo / Redo tuşu (bırakılması da yutulur)
    int gFsKey = 0;     // kancanın yuttuğu F11 / F / Esc tuşu (tekrarı ve bırakılması da yutulur)

    LRESULT CALLBACK spaceHookProc (int code, WPARAM wp, LPARAM lp)
    {
        const bool up = (lp & (1u << 31)) != 0, repeat = (lp & (1u << 30)) != 0;
        if (code == HC_ACTION && wp == VK_SPACE)
            for (auto* e : gHooked)
                if (e->wantsSpace())
                {
                    if (! up && ! repeat)   // ilk basış; tekrar ve bırakma sadece yutulur
                        juce::MessageManager::callAsync ([w = juce::Component::SafePointer<MadenciEditor> (e)] { if (w != nullptr) w->spaceFromHook(); });
                    return 1;
                }

        // Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z: sadece odak bizim penceredeyse VE geri alınacak / ileri alınacak bir şey varsa yutulur; yoksa DAW'a gider
        if (code == HC_ACTION && (wp == 'Z' || wp == 'Y'))
        {
            if (up && gHistKey == (int) wp) { gHistKey = 0; return 1; }   // yuttuğumuz tuşun bırakılması da yutulur
            if (! up && (GetKeyState (VK_CONTROL) & 0x8000) && ! (GetKeyState (VK_MENU) & 0x8000))
            {
                const bool redo = wp == 'Y' || (GetKeyState (VK_SHIFT) & 0x8000) != 0;
                for (auto* e : gHooked)
                    if (e->wantsSpace() && e->canStepHistory (redo))
                    {
                        gHistKey = (int) wp;
                        juce::MessageManager::callAsync ([w = juce::Component::SafePointer<MadenciEditor> (e), redo] { if (w != nullptr) w->historyFromHook (redo); });
                        return 1;
                    }
            }
        }
        // F11 / F: tam ekran aç-kapa, Esc: tam ekrandan çık. Sadece odak bizim penceredeyse ve bir metin kutusu değilse; Ctrl / Alt / Shift ile olanlar DAW'a gider
        if (code == HC_ACTION && (wp == VK_F11 || wp == 'F' || wp == VK_ESCAPE))
        {
            if (gFsKey == (int) wp && (up || repeat)) { if (up) gFsKey = 0; return 1; }
            const bool mod = (GetKeyState (VK_CONTROL) & 0x8000) || (GetKeyState (VK_MENU) & 0x8000) || (GetKeyState (VK_SHIFT) & 0x8000);
            if (! up && ! mod)
                for (auto* e : gHooked)
                    if (e->wantsSpace() && e->wantsFullscreenKey ((int) wp))
                    {
                        gFsKey = (int) wp;
                        juce::MessageManager::callAsync ([w = juce::Component::SafePointer<MadenciEditor> (e)] { if (w != nullptr) w->toggleFullscreen(); });
                        return 1;
                    }
        }
        return CallNextHookEx (nullptr, code, wp, lp);
    }
}

bool MadenciEditor::wantsFullscreenKey (int vk) const
{
    return vk != VK_ESCAPE || (fullscreen && ! timeline.popVisible());
}

// Tam ekran (fullscreen true): host'un üst pencerenin başlık / kenarlığı kaldırılıp monitörün tamamına oturtulur; false: eski stil ve konum geri gelir.
// Hem açarken hem 150 ms sonra çağrılır; host kendi boyutlandırmasıyla araya girse bile sonuç aynı kalır.
void MadenciEditor::applyNativeFullscreen()
{
    auto* peer = getPeer();
    HWND root = nullptr;
    if (peer != nullptr)
    {
        auto* me = (HWND) peer->getNativeHandle();
        root = GetAncestor (me, GA_ROOT);
        if (root == nullptr) root = me;
    }
    if (fullscreen)
    {
        if (root == nullptr) return;
        if (rootWnd == nullptr)   // ilk çağrı: eski durumu sakla, çerçeveyi kaldır
        {
            RECT wr; GetWindowRect (root, &wr);
            savedRect = { wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top };
            savedStyle = (juce::int64) GetWindowLongPtr (root, GWL_STYLE);
            rootWnd = root;
            SetWindowLongPtr (root, GWL_STYLE, (LONG_PTR) savedStyle & ~(LONG_PTR) (WS_CAPTION | WS_THICKFRAME));
        }
        MONITORINFO mi { sizeof (mi) };
        if (GetMonitorInfo (MonitorFromWindow ((HWND) rootWnd, MONITOR_DEFAULTTONEAREST), &mi))
            SetWindowPos ((HWND) rootWnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                          mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    }
    else if (rootWnd != nullptr)
    {
        auto* w = (HWND) rootWnd;
        if (IsWindow (w))
        {
            SetWindowLongPtr (w, GWL_STYLE, (LONG_PTR) savedStyle);
            SetWindowPos (w, nullptr, savedRect.getX(), savedRect.getY(), savedRect.getWidth(), savedRect.getHeight(),
                          SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        rootWnd = nullptr;
    }
}

bool MadenciEditor::wantsSpace() const
{
    if (dynamic_cast<juce::TextInputTarget*> (juce::Component::getCurrentlyFocusedComponent()) != nullptr) return false;   // yeniden adlandırma kutusu Boşluk'u kullanır
    auto* peer = getPeer();
    if (peer == nullptr) return false;
    auto* me = (HWND) peer->getNativeHandle();
    auto* f = GetFocus();
    return f != nullptr && (f == me || IsChild (me, f));
}

void spaceHookAdd (MadenciEditor& e)
{
    gHooked.push_back (&e);
    if (gHook == nullptr) gHook = SetWindowsHookExW (WH_KEYBOARD, spaceHookProc, nullptr, GetCurrentThreadId());
}

void spaceHookRemove (MadenciEditor& e)
{
    gHooked.erase (std::remove (gHooked.begin(), gHooked.end(), &e), gHooked.end());
    if (gHooked.empty() && gHook != nullptr) { UnhookWindowsHookEx (gHook); gHook = nullptr; }
}
#endif