#pragma once
#include "Shared.h"

// Plugin'e ait, DAW'ın Undo/Redo'sundan bağımsız geçmiş. Sadece message thread'de çalışır; audio thread'e hiç dokunmaz.
// Saklanan şey: efekt listesinin (parametreler, konum, uzunluk...) paylaşılan, değişmez anlık görüntüsü (shared_ptr). Waveform / ham ses YOK.

inline bool sameFx (const Effect& a, const Effect& b)
{
    const auto eq = [] (const float* x, const float* y) { return std::equal (x, x + kPanN, y); };
    return a.id == b.id && a.type == b.type && a.start == b.start && a.length == b.length && std::equal (a.p, a.p + 3, b.p)
        && a.div == b.div && a.muted == b.muted && a.fan == b.fan && a.fanDiv == b.fanDiv && a.fanDepth == b.fanDepth
        && a.panPos == b.panPos && a.dark == b.dark && a.fadeIn == b.fadeIn && a.fadeOut == b.fadeOut && a.fadeInC == b.fadeInC && a.fadeOutC == b.fadeOutC && a.wet == b.wet
        && a.pingPong == b.pingPong && a.mode == b.mode && a.fanSmooth == b.fanSmooth && a.reverb == b.reverb
        && a.tail == b.tail && a.rnd == b.rnd && a.scale == b.scale
        && a.subs.size() == b.subs.size() && std::equal (a.subs.begin(), a.subs.end(), b.subs.begin(), [] (const Effect& x, const Effect& y) { return sameFx (x, y); }) && eq (a.lvl, b.lvl) && eq (a.pan, b.pan) && eq (a.wc, b.wc)
        && std::equal (&a.ac[0][0], &a.ac[0][0] + kNumKnobs * kPanN, &b.ac[0][0]);
}

class FxHistory : private juce::DeletedAtShutdown
{
public:
    using Snap = std::shared_ptr<const std::vector<Effect>>;

    static FxHistory& get() { auto*& p = inst(); if (p == nullptr) p = new FxHistory(); return *p; }
    static FxHistory* peek() { return inst(); }   // kapanış sırasında yeniden yaratmaz

    // Aralarındaki tüm değişiklikler TEK işlem olur (knob / slider / timeline sürüklemesi, toplu işlemler). İç içe kullanılabilir.
    void beginGesture() { ++depth; lastMs = juce::Time::getMillisecondCounter(); }
    void endGesture()   { if (depth > 0 && --depth == 0) commit(); }
    struct Group { Group() { get().beginGesture(); } ~Group() { if (auto* h = peek()) h->endGesture(); } };

    // Fare bırakma olayı kaybolursa (odak çalındı vb.) açık kalan sürüklemeyi kapatır; editör zamanlayıcısından çağrılır
    void flushStale()
    {
        if (depth > 0 && ! juce::ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown() && juce::Time::getMillisecondCounter() - lastMs > 1500)
            flush();
    }

    bool canUndo() const { return um.canUndo(); }
    bool canRedo() const { return um.canRedo(); }
    bool undo() { return step (true); }
    bool redo() { return step (false); }
    unsigned revision() const { return rev; }   // undo / redo / clear sonrası artar: arayüz kendini yeniler

    void clear()   // proje durumu yüklendi: eski anlık görüntüler geçersiz
    {
        if (! juce::MessageManager::existsAndIsCurrentThread()) { juce::MessageManager::callAsync ([] { if (auto* h = peek()) h->clear(); }); return; }
        depth = 0; pend.clear(); um.clearUndoHistory(); ++rev;
    }

private:
    struct Act : juce::UndoableAction
    {
        Act (std::weak_ptr<TrackState> t, Snap b, Snap a) : w (std::move (t)), before (std::move (b)), after (std::move (a)) {}
        bool perform() override { if (fresh) { fresh = false; return true; } return apply (after); }   // ilk çağrıda değişiklik zaten uygulanmış
        bool undo() override { return apply (before); }
        bool apply (const Snap& s) { if (auto t = w.lock()) t->setEffectsPtr (s); return true; }   // kayıt kancasını tetiklemez
        std::weak_ptr<TrackState> w;
        Snap before, after;
        bool fresh = true;
    };
    struct Pending { const TrackState* raw; std::weak_ptr<TrackState> w; Snap before, after; };

    FxHistory() { gFxRecord = &record; }
    ~FxHistory() override { gFxRecord = nullptr; inst() = nullptr; }
    static FxHistory*& inst() { static FxHistory* p = nullptr; return p; }

    static bool sameList (const Snap& a, const Snap& b)
    {
        return a->size() == b->size() && std::equal (a->begin(), a->end(), b->begin(), [] (const Effect& x, const Effect& y) { return sameFx (x, y); });
    }

    static void record (TrackState& t, const Snap& before, const Snap& after)   // TrackState::setEffects çağırır (message thread)
    {
        if (! juce::MessageManager::existsAndIsCurrentThread()) return;
        auto& h = get();
        const auto it = std::find_if (h.pend.begin(), h.pend.end(), [&t] (const Pending& p) { return p.raw == &t; });
        if (it != h.pend.end()) it->after = after;                          // sürükleme: ilk "önce", son "sonra" kalır
        else h.pend.push_back ({ &t, t.weak_from_this(), before, after });
        if (h.depth == 0) h.commit();
    }

    void flush() { depth = 0; commit(); }

    void commit()
    {
        auto items = std::move (pend);
        pend.clear();
        items.erase (std::remove_if (items.begin(), items.end(), [] (const Pending& p) { return sameList (p.before, p.after); }), items.end());
        if (items.empty()) return;
        um.beginNewTransaction();   // yeni işlem redo geçmişini düşürür (UndoManager::perform)
        for (auto& p : items) um.perform (new Act (p.w, p.before, p.after));
    }

    bool step (bool isUndo)
    {
        flush();
        if (isUndo ? ! um.canUndo() : ! um.canRedo()) return false;
        const bool ok = isUndo ? um.undo() : um.redo();
        ++rev;
        return ok;
    }

    juce::UndoManager um { 1, 100 };   // birim sınırı 1 + en az 100 işlem = tam 100 işlem saklanır, eskiler düşer
    std::vector<Pending> pend;
    int depth = 0;
    juce::uint32 lastMs = 0;
    unsigned rev = 0;

    JUCE_DECLARE_NON_COPYABLE (FxHistory)
};
