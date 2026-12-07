#pragma once
#include "PluginProcessor.h"
#include <juce_opengl/juce_opengl.h>
#include "Timeline.h"

// Nota seçici (stutter / fan hızı): solda küçük etiket, yanında çipler
struct ChipBar : juce::Component
{
    juce::StringArray items;
    juce::String label;
    int sel = 0;
    juce::Colour col { Pal::accent };
    std::function<void (int)> onPick;

    juce::Rectangle<float> chips() const { return getLocalBounds().toFloat().withTrimmedLeft (label.isEmpty() ? 0.f : 46.f); }

    void paint (juce::Graphics& g) override
    {
        if (label.isNotEmpty())
        {
            g.setColour (Pal::dim);
            g.setFont (uiFont (11.f, true).withExtraKerningFactor (0.06f));
            g.drawText (label, getLocalBounds().withWidth (44), juce::Justification::centredLeft, false);
        }
        const auto c = chips();
        const float w = c.getWidth() / (float) juce::jmax (1, items.size());
        for (int i = 0; i < items.size(); ++i)
        {
            const auto r = juce::Rectangle<float> (c.getX() + w * (float) i, 0.f, w, (float) getHeight()).reduced (2.f);
            const bool on = i == sel;
            if (on) g.setGradientFill (juce::ColourGradient (col.brighter (0.2f), 0.f, r.getY(), col.darker (0.1f), 0.f, r.getBottom(), false));
            else g.setColour (juce::Colours::white.withAlpha (0.06f));
            g.fillRoundedRectangle (r, 9.f);
            g.setColour (on ? Pal::bg : Pal::dim);
            g.setFont (uiFont (12.f, true));
            g.drawText (items[i], r.toNearestInt(), juce::Justification::centred);
        }
    }
    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto c = chips();
        const int i = juce::jlimit (0, items.size() - 1, (int) (((float) e.x - c.getX()) / (c.getWidth() / (float) items.size())));
        if (i != sel) { sel = i; repaint(); if (onPick) onPick (i); }
    }
};

// Kartın sağ üstündeki çarpı
struct CloseBtn : juce::Component, juce::SettableTooltipClient
{
    std::function<void()> onClick;
    CloseBtn() { setMouseCursor (juce::MouseCursor::PointingHandCursor); setTooltip (TR ("Kaldır")); }
    void paint (juce::Graphics& g) override
    {
        if (isMouseOver()) { g.setColour (juce::Colours::white.withAlpha (0.09f)); g.fillEllipse (getLocalBounds().toFloat().reduced (1.f)); }
        const auto r = getLocalBounds().toFloat().reduced (8.f);
        g.setColour (isMouseOver() ? Pal::text : Pal::dim);
        g.drawLine (r.getX(), r.getY(), r.getRight(), r.getBottom(), 1.6f);
        g.drawLine (r.getRight(), r.getY(), r.getX(), r.getBottom(), 1.6f);
    }
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseUp (const juce::MouseEvent& e) override { if (e.mouseWasClicked() && contains (e.getPosition()) && onClick) onClick(); }
};

// Track renkleri düğmesi: sol tık = aç / kapat, sağ tık = Kapalı / Tam / Kısmi menüsü
struct ColourBtn : juce::Component, juce::SettableTooltipClient
{
    juce::Path icon = Icon::palette();
    bool on = false;
    std::function<void()> onLeft, onRight;
    ColourBtn() { setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (1.f);
        if (on || isMouseOver())
        {
            g.setColour (on ? Pal::accent.withAlpha (0.22f) : Pal::text.withAlpha (0.07f));
            g.fillRoundedRectangle (r, 9.f);
        }
        g.setColour (on ? Pal::accent.brighter (0.45f) : Pal::text.withAlpha (isMouseOver() ? 1.f : 0.8f));
        g.fillPath (icon, icon.getTransformToScaleToFit (r.reduced (r.getWidth() * 0.22f), true));
    }
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! contains (e.getPosition())) return;
        if (e.mods.isPopupMenu()) { if (onRight) onRight(); }
        else if (onLeft) onLeft();
    }
};

// Kartlar arası geçiş çentiği (dir: -1 sol, +1 sağ)
struct Notch : juce::Component
{
    int dir = 1;
    juce::Colour col { Pal::faint };
    std::function<void()> onClick;
    Notch() { setMouseCursor (juce::MouseCursor::PointingHandCursor); }
    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (isMouseOver() ? col.withAlpha (0.9f) : Pal::card);
        g.fillRoundedRectangle (r, 8.f);
        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawRoundedRectangle (r.reduced (0.5f), 8.f, 1.f);
        const auto c = r.getCentre();
        const float d = (float) dir * 3.5f;
        juce::Path p;
        p.startNewSubPath (c.x - d, c.y - 7.f); p.lineTo (c.x + d, c.y); p.lineTo (c.x - d, c.y + 7.f);
        g.setColour (isMouseOver() ? Pal::bg : Pal::dim);
        g.strokePath (p, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseUp (const juce::MouseEvent& e) override { if (e.mouseWasClicked() && contains (e.getPosition()) && onClick) onClick(); }
};

// Tek efektin kontrol kartı (ana efekt, FAN katmanı ya da EKLE ile eklenen efekt)
class FxCard : public juce::Component
{
public:
    static constexpr int kPad = 18, kS = 24;   // kS: gölge payı (kartın görünen gövdesi bunun içinde)
    juce::Colour accent { Pal::faint };
    int levelIdx = -1;               // k[] içinde Seviye'nin indeksi (efekte göre 0..2), yoksa -1
    juce::Label title;
    Knob k[kNumKnobs];               // 0..2 efektin kendi kontrolleri (sonuncusu Seviye), 3 FAN derinliği, 4 Pan, 5 Mod (reverb / telefon), 6 Dry/Wet, 7 Ping Pong, 8 FAN yumuşatma, 9 Stutter reverb, 10 Karanlık, 11 Kuyruk, 12 Humanize (Harmony), 13 Scale
    ChipBar notes, fanNotes;         // Stutter / Delay hızı, FAN hızı
    CloseBtn close;
    juce::Rectangle<int> sep;        // sağ grubu ayıran çizgi

    FxCard()
    {
        title.setFont (uiFont (15.f, true));
        title.setInterceptsMouseClicks (false, false);
        for (auto* c : std::initializer_list<juce::Component*> { &title, &notes, &fanNotes, &close })
            addAndMakeVisible (c);
        for (auto& kn : k) addChildComponent (kn);
    }

    // Pan, Dry/Wet, Seviye kartın en sağında, diğer kontrollerden dikey çizgiyle ayrılır
    bool isRight (int i) const { return i == levelIdx || i == 4 || i == 6; }

    int wantedW() const
    {
        int nl = 0, nr = 0; for (int i = 0; i < kNumKnobs; ++i) if (k[i].isVisible()) (isRight (i) ? nr : nl)++;
        const int chips = notes.isVisible() || fanNotes.isVisible() ? 470 : 0;
        return juce::jmax (chips, 2 * kPad + (nl + nr) * 94 - 10 + (nl > 0 && nr > 0 ? 18 : 0), 250);
    }
    juce::Rectangle<int> body() const { return getLocalBounds().reduced (kS); }
    bool hitTest (int x, int y) override { return body().contains (x, y); }   // gölge payı tıklamayı timeline'a bırakır
    int wantedH() const { return 14 + 24 + 6 + 112 + (notes.isVisible() ? 36 : 0) + (fanNotes.isVisible() ? 36 : 0) + 14; }

    void paint (juce::Graphics& g) override
    {
        const auto c = body().toFloat();
        constexpr float R = 22.f;
        juce::Path p; p.addRoundedRectangle (c, R);
        // derinlik: geniş ortam gölgesi + sıkı temas gölgesi
        juce::DropShadow (juce::Colours::black.withAlpha (0.50f), 22, { 0, 12 }).drawForPath (g, p);
        juce::DropShadow (juce::Colours::black.withAlpha (0.32f), 5, { 0, 2 }).drawForPath (g, p);

        juce::Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (p, {});
        g.setGradientFill (juce::ColourGradient (Pal::card.brighter (0.14f), 0.f, c.getY(), Pal::card.darker (0.22f), 0.f, c.getBottom(), false));
        g.fillRect (c);
        // efekt renginde çok hafif ışıma (sol üstten)
        g.setGradientFill (juce::ColourGradient (accent.withAlpha (0.16f), c.getX() + 36.f, c.getY() + 10.f, accent.withAlpha (0.f), c.getX() + c.getWidth() * 0.75f, c.getY() + 10.f, true));
        g.fillRect (c);
        // üst parlama
        g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.07f), 0.f, c.getY(), juce::Colours::white.withAlpha (0.f), 0.f, c.getY() + 46.f, false));
        g.fillRect (c);
        g.setColour (juce::Colours::white.withAlpha (0.06f));   // başlık altı ince çizgi
        g.fillRect (c.getX() + (float) kPad, c.getY() + 14.f + 24.f + 3.f, c.getWidth() - 2.f * (float) kPad, 1.f);
        if (! sep.isEmpty())
        {
            juce::ColourGradient gr (juce::Colours::white.withAlpha (0.f), 0.f, (float) sep.getY(), juce::Colours::white.withAlpha (0.f), 0.f, (float) sep.getBottom(), false);
            gr.addColour (0.5, juce::Colours::white.withAlpha (0.14f));
            g.setGradientFill (gr);
            g.fillRect (sep);
        }
        g.setColour (accent.withAlpha (0.28f));   // başlık noktası + ışıma
        g.fillEllipse (c.getX() + 17.f, c.getY() + 23.f, 14.f, 14.f);
        g.setColour (accent);
        g.fillEllipse (c.getX() + 20.f, c.getY() + 26.f, 8.f, 8.f);

    }

    void paintOverChildren (juce::Graphics& g) override
    {
        const auto c = body().toFloat().reduced (0.5f);   // cam kenar: üstte parlak, altta sönük
        g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.22f), 0.f, c.getY(), juce::Colours::white.withAlpha (0.04f), 0.f, c.getBottom(), false));
        g.drawRoundedRectangle (c, 22.f, 1.f);
    }

    void resized() override
    {
        auto in = body().reduced (kPad, 14);
        auto row0 = in.removeFromTop (24);
        if (close.isVisible()) close.setBounds (row0.removeFromRight (24).translated (4, 0));
        row0.removeFromLeft (20);
        title.setBounds (row0);
        in.removeFromTop (6);
        auto kr = in.removeFromTop (112);
        std::vector<int> right, left;
        for (int i : { levelIdx, 4, 6 }) if (i >= 0 && k[i].isVisible()) right.push_back (i);
        for (int i : { 0, 1, 2, 12, 5, 13, 11, 7, 10, 9, 3, 8 }) if (i != levelIdx && k[i].isVisible()) left.push_back (i);
        auto rr = kr.removeFromRight (right.empty() ? 0 : (int) right.size() * 94 - 10);
        sep = left.empty() || right.empty() ? juce::Rectangle<int>() : juce::Rectangle<int> (rr.getX() - 9, kr.getY() + 12, 1, kr.getHeight() - 24);
        for (int i : right) { k[i].setBounds (rr.removeFromLeft (84)); rr.removeFromLeft (10); }
        for (int i : left) { k[i].setBounds (kr.removeFromLeft (84)); kr.removeFromLeft (10); }
        if (notes.isVisible())    notes.setBounds (in.removeFromTop (36).withTrimmedTop (4));
        if (fanNotes.isVisible()) fanNotes.setBounds (in.removeFromTop (36).withTrimmedTop (4));
    }
};

// Efekt kontrolleri: timeline'ın sağ alt köşesinde. Ana efektin kartı + EKLE ile eklenenler yan yana dizilir; çentiklerle sağa / sola geçilir,
// aynı anda en çok 3 kart görünür (sığdığı kadar). Giriş, çıkış ve kartlar arası geçişin hepsi aynı yumuşak kayma + solma hareketini kullanır.
class FxPanel : public juce::Component, private juce::Timer
{
public:
    std::vector<std::unique_ptr<FxCard>> cards;
    std::function<void (int)> onClose;   // kartın çarpısı: kart indeksi
    int last = 0;                        // en sağda görünen kart

    FxPanel()
    {
        setInterceptsMouseClicks (false, true);   // panelin boş yeri tıklamayı timeline'a bırakır
        for (auto* n : { &leftN, &rightN }) addChildComponent (*n);
        leftN.dir = -1; rightN.dir = 1;
        leftN.onClick = [this] { go (last - 1); };
        rightN.onClick = [this] { go (last + 1); };
        setVisible (false);
    }

    void resizeCards (int n)
    {
        while ((int) cards.size() < n)
        {
            const int idx = (int) cards.size();
            cards.push_back (std::make_unique<FxCard>());
            cards.back()->close.onClick = [this, idx] { if (onClose) onClose (idx); };
            addChildComponent (*cards.back());
            cx.push_back (1e6f); al.push_back (0.f); tx.push_back (0.f);   // 1e6: henüz yerleşmedi, sağdan kayarak gelir
        }
        while ((int) cards.size() > n) { cards.pop_back(); cx.pop_back(); al.pop_back(); tx.pop_back(); }
    }

    void setArea (juce::Rectangle<int> a) { setBounds (a); arrange(); if (! isTimerRunning()) { cx = tx; place(); } }
    void slideIn()  { go (true); }
    void slideOut() { go (false); }

    // içerik değişince (kontroller açılıp kapanınca, kart eklenince / çıkınca) boyut / yerleşim yenilenir
    void relayout()
    {
        for (auto& c : cards) c->setSize (c->wantedW() + 2 * FxCard::kS, c->wantedH() + 2 * FxCard::kS);
        for (auto& c : cards) c->resized();
        arrange(); if (isVisible()) startTimerHz (60); repaint();
    }

private:
    static constexpr int kMargin = 14, kGap = 10, kNotch = 18, kOff = 40;
    Notch leftN, rightN;
    std::vector<float> cx, al, tx;   // kartın şimdiki x'i / opaklığı / hedef x'i (panel koordinatı, görünen gövdenin sol kenarı)
    bool open = false;
    double lastTick = 0.0;
    int first = 0;

    static double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }

    // pencere: en sağdaki karttan sola doğru en çok 3 kart, sığdığı kadar
    void arrange()
    {
        const int n = (int) cards.size();
        if (n == 0) return;
        last = juce::jlimit (0, n - 1, last);
        const int sideN = n > 1 ? kNotch : 0, maxW = juce::jmax (200, getWidth() - 2 * kMargin - 2 * sideN);
        int count = 0, w = 0;
        for (int i = last; i >= 0 && count < 3; --i)
        {
            const int wi = cards[(size_t) i]->wantedW();
            if (count > 0 && w + kGap + wi > maxW) break;
            w += (count > 0 ? kGap : 0) + wi; ++count;
        }
        first = last - count + 1;
        const float R = (float) (getWidth() - kMargin - sideN);
        float x = R;
        for (int i = last; i >= first; --i) { x -= (float) cards[(size_t) i]->wantedW(); tx[(size_t) i] = x; x -= (float) kGap; }
        for (int i = 0; i < first; ++i) tx[(size_t) i] = tx[(size_t) first] - (float) cards[(size_t) i]->wantedW() - (float) kOff;   // sola kayıp solar
        for (int i = last + 1; i < n; ++i) tx[(size_t) i] = R + (float) kOff;                                                           // sağdan gelir
        if (! open) for (int i = 0; i < n; ++i) tx[(size_t) i] = R + (float) kOff;                                                      // kapanış: hepsi sağa kayıp solar
        for (int i = 0; i < n; ++i) if (cx[(size_t) i] > 1e5f) cx[(size_t) i] = R + (float) kOff;
    }

    void go (int newLast)
    {
        newLast = juce::jlimit (0, juce::jmax (0, (int) cards.size() - 1), newLast);
        if (newLast == last) return;
        last = newLast; arrange(); lastTick = nowMs(); startTimerHz (60);
    }

    void go (bool in)
    {
        if (in == open && isVisible()) return;
        if (! in && ! isVisible()) return;
        const bool wasHidden = ! isVisible();
        open = in;
        if (wasHidden)   // sıfırdan açılış: kartlar sağ kenarın dışında şeffaf başlar, kart değişimiyle aynı hareketle gelir
        {
            setVisible (true);
            arrange();
            for (size_t i = 0; i < cx.size(); ++i) { cx[i] = (float) (getWidth() - kMargin) + (float) kOff; al[i] = 0.f; }
        }
        else arrange();
        lastTick = nowMs(); startTimerHz (60);
    }

    void place()
    {
        const int n = (int) cards.size();
        for (int i = 0; i < n; ++i)
        {
            auto& c = *cards[(size_t) i];
            const bool show = al[(size_t) i] > 0.02f;
            c.setVisible (show);
            if (! show) continue;
            c.setAlpha (al[(size_t) i]);
            c.setBounds ((int) std::lround (cx[(size_t) i]) - FxCard::kS, getHeight() - c.wantedH() - kMargin - FxCard::kS, c.wantedW() + 2 * FxCard::kS, c.wantedH() + 2 * FxCard::kS);
        }
        const bool multi = n > 1 && open;
        auto tab = [&] (Notch& nt, int i, bool on, bool leftSide)
        {
            nt.setVisible (multi && on);
            if (! (multi && on)) return;
            auto& c = *cards[(size_t) i];
            nt.col = c.accent;
            const int h = 56, bx = c.getX() + FxCard::kS, bw = c.wantedW();
            nt.setBounds (leftSide ? bx - kNotch : bx + bw, c.getY() + FxCard::kS + (c.wantedH() - h) / 2, kNotch, h);
        };
        tab (leftN, first, last > 0 && n > 0, true);
        tab (rightN, last, last < n - 1, false);
    }

    // tek hareket: her kare hedefe %30 yaklaşır (kare hızından bağımsız), kart aynı anda solar / belirir
    void timerCallback() override
    {
        const double now = nowMs();
        const float k = 1.f - std::pow (0.7f, (float) juce::jlimit (0.0, 100.0, now - lastTick) * 0.06f);   // 16.7 ms'de ≈ 0.30
        lastTick = now;
        bool moving = false;
        for (size_t i = 0; i < cx.size(); ++i)
        {
            const float a = open && (int) i >= first && (int) i <= last ? 1.f : 0.f;
            cx[i] += (tx[i] - cx[i]) * k; al[i] += (a - al[i]) * k;
            if (std::abs (tx[i] - cx[i]) < 0.5f && std::abs (a - al[i]) < 0.02f) { cx[i] = tx[i]; al[i] = a; }
            else moving = true;
        }
        place();
        if (! moving) { stopTimer(); if (! open) setVisible (false); }
    }
};

class MadenciEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit MadenciEditor (MadenciProcessor&);
    ~MadenciEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;   // timeline dışında (düğme, panel, boş alan) odak olsa da Boşluk transport'u çalıştırır

    bool stepHistory (bool redo);
    void toggleFullscreen();                             // tam ekran: host penceresini monitörün tamamına alır / eski boyutuna döndürür
    bool isFullscreen() const { return fullscreen; }                        // Undo / Redo; yapılacak bir şey yoksa false (tuş DAW'a kalır)

   #if JUCE_WINDOWS
    bool wantsFullscreenKey (int vk) const;              // host klavye kancası: F11 / F her zaman, Esc sadece tam ekrandayken (ve menü açık değilken)
    bool wantsSpace() const;                             // host klavye kancası için: odak bu editör penceresinde mi (ve bir metin kutusu değil mi)
    void spaceFromHook() { timeline.handleSpace(); }
    bool canStepHistory (bool redo) const { auto& h = FxHistory::get(); return redo ? h.canRedo() : h.canUndo(); }
    void historyFromHook (bool redo) { stepHistory (redo); }
   #endif

private:
    MadenciProcessor& proc;
    MadenciLook look;
    juce::TooltipWindow tooltip { this, 450 };
    TimelineComponent timeline;
    FxPanel panel;
    juce::TextButton scanBtn { "Tara" };
    juce::TextButton gpuBtn { "GPU" }, perfBtn { "FPS" };   // render modu (GPU / CPU) ve FPS + çizim süresi sayacı
    ColourBtn colourBtn;
    int lastColourOn = 1;       // sol tıkla açılınca dönülecek mod
    IconButton prevBtn, playBtn, loopBtn, undoBtn, redoBtn, fullBtn;
    bool fullscreen = false;
    int savedW = 0, savedH = 0;
    void applyNativeFullscreen();   // Windows: host penceresinin çerçevesini kaldırıp monitöre oturtur / geri verir (tekrar çağrılması zararsız)
   #if JUCE_WINDOWS
    void* rootWnd = nullptr;
    juce::int64 savedStyle = 0;
    juce::Rectangle<int> savedRect;
   #endif
    juce::Label timeLabel, status;
    juce::Rectangle<int> barR;
    juce::String toastText;
    juce::uint32 toastUntil = 0;
    bool wasPlaying = false;
    unsigned seenRev = 0;
    std::vector<int> cardMap;   // kart -> efekt: -1 ana efekt, -2 FAN katmanı, >= 0 alt efekt sırası
    int shownId = -1, shownCount = 0;

    // GPU (OpenGL) çizim. Başlatılamazsa ya da kapatılırsa JUCE'un yazılım (CPU) çizimi devam eder.
    struct GlWatch : juce::OpenGLRenderer
    {
        std::atomic<bool> ready { false };
        void newOpenGLContextCreated() override { ready = true; }
        void renderOpenGL() override {}
        void openGLContextClosing() override { ready = false; }
    };
    GlWatch glWatch;          // glCtx'ten ÖNCE bildirilir: sonra yıkılır
    juce::OpenGLContext glCtx;
    bool gpuOn = false;
    juce::uint32 gpuSince = 0;
    void setGpu (bool on);
    void setPerf (bool on);
    void styleToggle (juce::TextButton&, bool on);

    void timerCallback() override;
    void refreshPanel();
    void syncValues();
    void editCard (int ci, const std::function<void (Effect&)>& fn);   // kartın efektini düzenler (ana efekt, FAN katmanı ya da alt efekt)
    void bindCard (int ci);
    void removeCard (int ci);
    void showToast (const juce::String&);
    void setColourMode (int m);
    void openAuto (int ki, juce::Component& src, int sub);   // ki: kontrol indeksi (FxCard::k). sub: -1 ana efekt, >= 0 alt efekt

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MadenciEditor)
};
