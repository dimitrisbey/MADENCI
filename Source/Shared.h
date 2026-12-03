#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <memory>
#include <vector>

#define TR(s) juce::String::fromUTF8 (s)

enum FxType { ReverseReverb = 0, Stutter = 1, Thick = 2, NumFx = 3 };

struct ParamDef { const char* name; float mn, mx, def; };
struct FxInfo   { const char* name; juce::uint32 colour; ParamDef p[2]; double defLen, maxLen; };

inline const FxInfo& fxInfo (int t)
{
    static const FxInfo info[NumFx] = {
        { "Reverse Reverb", 0xff8e5bd6, { { "Oda", 0.1f, 1.0f, 0.7f },       { "Seviye", 0.0f, 1.5f, 0.8f } }, 0.6, 0.9 },
        { "Stutter",        0xffe0a030, { { "Dilim (ms)", 30.f, 500.f, 120.f }, { "Karışım", 0.0f, 1.0f, 1.0f } }, 0.6, 30.0 },
        { "Kalın Ses",      0xff2fa4a9, { { "Pitch (st)", -12.f, 0.f, -5.f },  { "Seviye", 0.0f, 1.5f, 0.7f } }, 1.0, 600.0 }
    };
    return info[juce::jlimit (0, (int) NumFx - 1, t)];
}

struct Effect
{
    int id = 0, type = 0;
    double start = 0.0, length = 0.5;   // saniye, host timeline
    float p[2] = { 0.f, 0.f };
};

inline int nextEffectId() { static std::atomic<int> c { 1 }; return c++; }

inline Effect makeEffect (int type, double start)
{
    const auto& fi = fxInfo (type);
    Effect e;
    e.id = nextEffectId(); e.type = type; e.start = start; e.length = fi.defLen;
    e.p[0] = fi.p[0].def; e.p[1] = fi.p[1].def;
    return e;
}

// Bir vokal track'inin (= plugin instance'ının) paylaşılan durumu. UI ve audio thread bunu kullanır.
struct TrackState
{
    static constexpr int kBuckets = 90000;        // 30 dk
    static constexpr double kBucketSec = 0.02;

    TrackState() : peaks (new std::atomic<float>[kBuckets])
    {
        for (int i = 0; i < kBuckets; ++i) peaks[(size_t) i].store (-1.0f);   // -1 = henüz duyulmadı
    }

    juce::String name;
    std::atomic<bool> alive { true }, playing { false };
    std::atomic<double> playTime { 0.0 };
    std::unique_ptr<std::atomic<float>[]> peaks;

    std::shared_ptr<const std::vector<Effect>> getEffects()
    {
        const juce::SpinLock::ScopedLockType l (lock);
        return effects;
    }
    void setEffects (std::vector<Effect> v)
    {
        std::shared_ptr<const std::vector<Effect>> p = std::make_shared<std::vector<Effect>> (std::move (v));
        const juce::SpinLock::ScopedLockType l (lock);
        effects = p;
    }
    bool tryGetEffects (std::shared_ptr<const std::vector<Effect>>& out)   // audio thread
    {
        const juce::SpinLock::ScopedTryLockType l (lock);
        if (! l.isLocked()) return false;
        out = effects;
        return true;
    }

private:
    juce::SpinLock lock;
    std::shared_ptr<const std::vector<Effect>> effects = std::make_shared<std::vector<Effect>>();
};

// Aynı process'teki tüm MADENCI instance'ları. shortcut: sadece aynı process, host plugin'leri ayrı process'e izole ederse çalışmaz.
class Registry
{
public:
    static Registry& get() { static Registry r; return r; }

    void add (const std::shared_ptr<TrackState>& t)
    {
        const juce::ScopedLock l (cs);
        t->name = "Vokal " + juce::String (++counter);
        tracks.push_back (t);
    }
    std::vector<std::shared_ptr<TrackState>> list()
    {
        const juce::ScopedLock l (cs);
        std::vector<std::shared_ptr<TrackState>> out;
        for (auto it = tracks.begin(); it != tracks.end();)
        {
            auto s = it->lock();
            if (s != nullptr && s->alive) { out.push_back (s); ++it; }
            else it = tracks.erase (it);
        }
        return out;
    }

private:
    juce::CriticalSection cs;
    std::vector<std::weak_ptr<TrackState>> tracks;
    int counter = 0;
};
