#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <atomic>
#include <cstdint>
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
        { "Stutter",        0xffe0a030, { { "BPM", 40.f, 240.f, 120.f },       { "Karışım", 0.0f, 1.0f, 1.0f } }, 1.0, 30.0 },
        { "Kalın Ses",      0xff2fa4a9, { { "Pitch (st)", -12.f, 0.f, -5.f },  { "Seviye", 0.0f, 1.5f, 0.7f } }, 1.0, 600.0 }
    };
    return info[juce::jlimit (0, (int) NumFx - 1, t)];
}

struct Effect
{
    int id = 0, type = 0;
    double start = 0.0, length = 0.5;   // saniye, host timeline
    float p[2] = { 0.f, 0.f };
    int div = 1;            // Stutter: 0 = 1/4, 1 = 1/8, 2 = 1/16
    bool autoBpm = true;    // Stutter: BPM'i host projesinden al (p[0] sadece elle modda kullanılır)
};

inline double stutterBeats (int div) { return 4.0 / (4 << juce::jlimit (0, 2, div)); }   // dilim uzunluğu, çeyrek nota cinsinden

// Disk önbelleği (waveform + kaynak ses, proje yeniden açılınca geri yüklenir) ve son MIDI çıkışı burada durur.
inline juce::File cacheDir()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("MADENCI");
}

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

    // Kaynak ses önbelleği: mono int16, 64k'lık parçalar, sadece duyulan yerler için ayrılır (5 dk ≈ 26 MB).
    static constexpr int kChunk = 1 << 16, kChunks = 4096;

    TrackState() : peaks (new std::atomic<float>[kBuckets]), audio (new std::atomic<std::int16_t*>[kChunks])
    {
        for (int i = 0; i < kBuckets; ++i) peaks[(size_t) i].store (-1.0f);   // -1 = henüz duyulmadı
        for (int i = 0; i < kChunks; ++i) audio[(size_t) i].store (nullptr);
    }
    ~TrackState() { clearAudio(); }

    std::int16_t* chunk (juce::int64 ci, bool create)
    {
        if (ci < 0 || ci >= kChunks) return nullptr;
        auto* c = audio[(size_t) ci].load (std::memory_order_acquire);
        if (c != nullptr || ! create) return c;
        auto* n = new std::int16_t[kChunk]();   // shortcut: audio thread'de ~1.5 sn'de bir ayırma, host'ta glitch olursa worker'a taşı
        if (audio[(size_t) ci].compare_exchange_strong (c, n, std::memory_order_acq_rel)) return n;
        delete[] n;
        return c;
    }
    void putAudio (juce::int64 pos, float x)   // audio thread
    {
        if (auto* c = chunk (pos >> 16, true))
            c[pos & (kChunk - 1)] = (std::int16_t) juce::roundToInt (juce::jlimit (-1.f, 1.f, x) * 32767.f);
    }
    bool readAudio (juce::int64 pos, juce::int64 n, float* dst)   // false: bu aralık hiç duyulmamış
    {
        for (juce::int64 i = 0; i < n; ++i)
        {
            auto* c = chunk ((pos + i) >> 16, false);
            if (c == nullptr) return false;
            dst[i] = (float) c[(pos + i) & (kChunk - 1)] * (1.f / 32767.f);
        }
        return true;
    }
    bool heard (juce::int64 pos, juce::int64 n, juce::int64 spb) const   // aralıktaki tüm waveform bucket'ları duyulmuş mu
    {
        for (auto b = pos / spb; b <= (pos + n - 1) / spb; ++b)
            if (b >= kBuckets || peaks[(size_t) b].load (std::memory_order_relaxed) < 0.f) return false;
        return true;
    }
    void clearAudio() { for (int i = 0; i < kChunks; ++i) delete[] audio[(size_t) i].exchange (nullptr); }
    void setAudioRate (double r) { if (audioSr != 0.0 && audioSr != r) clearAudio(); audioSr = r; }

    juce::String trackId = juce::Uuid().toString();   // disk önbelleği anahtarı, proje durumunda saklanır
    double audioSr = 0.0;                             // önbellekteki sesin sample rate'i (workLock altında)
    std::atomic<bool> dirty { false };
    std::atomic<double> hostBpm { 0.0 };              // 0 = host vermiyor

    // Editör kapanıp açılınca / proje yeniden açılınca kaybolmasın diye editörün değil track'in durumu (sadece message thread)
    struct Ui { double viewStart = 0.0, pps = 80.0; int selId = -1; std::weak_ptr<TrackState> selTrack; } ui;

    juce::String name;
    std::atomic<int> readyIds[32] {};   // swell'i hazır olan reverse reverb efekt id'leri
    void setReady (int id, bool on)
    {
        for (auto& r : readyIds) { int v = r.load(); if (v == id) { if (! on) r.store (0); return; } }
        if (on) for (auto& r : readyIds) { int z = 0; if (r.compare_exchange_strong (z, id)) return; }
    }
    bool isReady (int id) const { for (auto& r : readyIds) if (r.load() == id) return true; return false; }

    std::atomic<bool> alive { true }, playing { false };
    std::atomic<double> playTime { 0.0 };
    std::unique_ptr<std::atomic<float>[]> peaks;
    std::unique_ptr<std::atomic<std::int16_t*>[]> audio;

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

// Host'ta konum değiştirmek için: VST3 bunu desteklemez, bu yüzden MIDI Machine Control (MMC Locate) gönderilir.
// Studio One: Seçenekler > Harici Cihazlar > Ekle > PreSonus > MMC, "Receive From" = bu çıkışın bağlı olduğu port.
class HostSeek
{
public:
    static HostSeek& get() { static HostSeek h; return h; }

    static juce::String virtualName() { return "MADENCI (sanal port)"; }

    juce::StringArray devices() const
    {
        juce::StringArray a;
       #if JUCE_MAC || JUCE_LINUX
        a.add (virtualName());
       #endif
        for (auto& d : juce::MidiOutput::getAvailableDevices()) a.add (d.name);
        return a;
    }

    bool open (const juce::String& name)
    {
        const juce::ScopedLock l (cs);
        out.reset(); cur = {};
        cacheDir().createDirectory();
        cacheDir().getChildFile ("port.txt").replaceWithText (name);   // son seçim yeni instance'larda da hatırlansın
        if (name.isEmpty()) return true;
        std::unique_ptr<juce::MidiOutput> o;
       #if JUCE_MAC || JUCE_LINUX
        if (name == virtualName()) o = juce::MidiOutput::createNewDevice ("MADENCI");
       #endif
        if (o == nullptr)
            for (auto& d : juce::MidiOutput::getAvailableDevices())
                if (d.name == name) { o = juce::MidiOutput::openDevice (d.identifier); break; }
        if (o == nullptr) return false;
        out = std::move (o); cur = name;
        return true;
    }

    void restoreLast()
    {
        if (isOpen()) return;
        const auto n = cacheDir().getChildFile ("port.txt").loadFileAsString().trim();
        if (n.isNotEmpty()) open (n);
    }

    juce::String current() const { const juce::ScopedLock l (cs); return cur; }
    bool isOpen() const { const juce::ScopedLock l (cs); return out != nullptr; }

    bool locate (double sec)
    {
        const juce::ScopedLock l (cs);
        if (out == nullptr) return false;
        sec = juce::jmax (0.0, sec);
        const int whole = (int) sec;
        const double fr = (sec - whole) * 30.0;              // 30 fps non-drop
        const int frames = (int) fr, sub = (int) ((fr - frames) * 100.0);
        const juce::uint8 d[] = { 0x7f, 0x7f, 0x06, 0x44, 0x06, 0x01,
                                  (juce::uint8) (0x60 | ((whole / 3600) % 24)), (juce::uint8) ((whole / 60) % 60),
                                  (juce::uint8) (whole % 60), (juce::uint8) frames, (juce::uint8) sub };
        out->sendMessageNow (juce::MidiMessage::createSysExMessage (d, (int) sizeof (d)));
        return true;
    }

    bool command (juce::uint8 cmd)   // MMC: 0x01 Stop, 0x02 Play
    {
        const juce::ScopedLock l (cs);
        if (out == nullptr) return false;
        const juce::uint8 d[] = { 0x7f, 0x7f, 0x06, cmd };
        out->sendMessageNow (juce::MidiMessage::createSysExMessage (d, (int) sizeof (d)));
        return true;
    }

private:
    mutable juce::CriticalSection cs;
    std::unique_ptr<juce::MidiOutput> out;
    juce::String cur;
};
