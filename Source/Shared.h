#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#define TR(s) juce::String::fromUTF8 (s)

enum FxType { ReverseReverb = 0, Stutter = 1, Thick = 2, NumFx = 3 };

struct ParamDef { const char* name; float mn, mx, def, step; };
struct FxInfo   { const char* name; juce::uint32 colour; ParamDef p[2]; double defLen, maxLen; };

inline const FxInfo& fxInfo (int t)
{
    static const FxInfo info[NumFx] = {
        { "Reverse Reverb", 0xffbf5af2, { { "Oda", 0.1f, 1.0f, 0.7f, 0.01f },        { "Seviye", 0.0f, 1.5f, 0.8f, 0.01f } }, 0.6, 0.9 },
        { "Stutter",        0xffff9f0a, { { "Tekrar", 1.f, 16.f, 4.f, 1.f },         { "Seviye", 0.0f, 1.5f, 1.0f, 0.01f } }, 0.35, 3.0 },
        { "Kalın Ses",      0xff30d158, { { "Pitch (st)", -12.f, 0.f, -5.f, 0.1f },  { "Seviye", 0.0f, 1.5f, 0.7f, 0.01f } }, 1.0, 600.0 }
    };
    return info[juce::jlimit (0, (int) NumFx - 1, t)];
}

// Stutter hızı: nota değeri, çeyrek nota cinsinden (1/6, 1/12, 1/24 üçlemelerdir)
struct NoteDef { const char* name; double beats; };
constexpr int kNumNotes = 8;
inline const NoteDef& noteDef (int i)
{
    static const NoteDef n[kNumNotes] = { { "1/2", 2.0 }, { "1/4", 1.0 }, { "1/6", 2.0 / 3 }, { "1/8", 0.5 },
                                          { "1/12", 1.0 / 3 }, { "1/16", 0.25 }, { "1/24", 1.0 / 6 }, { "1/32", 0.125 } };
    return n[juce::jlimit (0, kNumNotes - 1, i)];
}

struct Effect
{
    int id = 0, type = 0;
    double start = 0.0, length = 0.5;   // saniye, host timeline
    float p[2] = { 0.f, 0.f };
    int div = 3;                        // Stutter: noteDef() indeksi
    bool muted = false;                 // susturulmuş efekt çalmaz, gri görünür
};

inline double effBpm (double host) { return host >= 20.0 ? host : 120.0; }   // host BPM vermiyorsa 120

// Stutter: tek tekrarın süresi, tekrar sayısı (toplam ön süre 8 sn'yi geçmez)
inline double stutterSlice (int div, double bpm) { return 60.0 / bpm * noteDef (div).beats; }
inline int stutterReps (const Effect& e, double bpm)
{
    return juce::jlimit (1, juce::jmax (1, (int) (8.0 / stutterSlice (e.div, bpm))), juce::roundToInt (e.p[0]));
}

// Efektin dayandığı kaynak ses aralığı (saniye cinsinden uzunluk): bu aralık duyulmuş (önbellekte) olmalı
inline double srcSeconds (const Effect& e, double bpm)
{
    if (e.type == ReverseReverb) return juce::jmin (e.length, 0.9);
    if (e.type == Stutter) return juce::jmin (e.length, stutterSlice (e.div, bpm));
    return 0.0;
}
// Efektin başlangıcından ÖNCE çalan süre (swell / stutter tekrarları)
inline double leadSeconds (const Effect& e, double bpm)
{
    if (e.type == ReverseReverb) return juce::jmin (e.length, 0.9);
    if (e.type == Stutter) return stutterReps (e, bpm) * stutterSlice (e.div, bpm);
    return 0.0;
}

// Disk önbelleği (waveform + kaynak ses, proje yeniden açılınca geri yüklenir), son MIDI çıkışı ve ayarlar burada durur.
inline juce::File cacheDir()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("MADENCI");
}

// Tüm instance'lar için ortak ayarlar
struct Settings
{
    std::atomic<bool> autoPrime { true };   // efekt değişince kaynağı MMC ile kendiliğinden tara
    std::atomic<double> syncMs { 0.0 };     // imleç gecikmesi: ses cihazı + host tamponu kadar geriden gösterilir
    static Settings& get() { static Settings s; return s; }
    void save() const
    {
        cacheDir().createDirectory();
        cacheDir().getChildFile ("settings.txt").replaceWithText ("auto=" + juce::String (autoPrime ? 1 : 0) + "\nsync=" + juce::String (syncMs.load()) + "\n");
    }
private:
    Settings()
    {
        for (auto& l : juce::StringArray::fromLines (cacheDir().getChildFile ("settings.txt").loadFileAsString()))
        {
            const auto k = l.upToFirstOccurrenceOf ("=", false, false), v = l.fromFirstOccurrenceOf ("=", false, false);
            if (k == "auto") autoPrime = v.getIntValue() != 0;
            if (k == "sync") syncMs = juce::jlimit (0.0, 1000.0, v.getDoubleValue());
        }
    }
};

// Kaynak taraması sırasında vokal çıkışı susturulur. Süreli: arayüz ölürse kendiliğinden biter.
inline std::atomic<juce::uint32> gSilentUntil { 0 };
inline bool silentNow() { return (juce::int32) (gSilentUntil.load (std::memory_order_relaxed) - juce::Time::getMillisecondCounter()) > 0; }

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
    static constexpr int kBuckets = 360000;       // 30 dk, 5 ms'lik waveform dilimleri (örnek sayısından bağımsız: dilim = 1/200 sn)
    static constexpr int kPerSec = 200;

    // Kaynak ses önbelleği: mono int16, 64k'lık parçalar, sadece duyulan yerler için ayrılır (5 dk ≈ 26 MB).
    // Her parça 256 örneklik sayfalara bölünür; sayfa ancak TAMAMI duyulunca "dolu" işaretlenir (kısmi veriyle swell üretilmez).
    static constexpr int kChunkBits = 16, kChunk = 1 << kChunkBits, kChunks = 4096, kPageBits = 8;
    struct Chunk
    {
        std::int16_t d[kChunk];
        std::atomic<std::uint8_t> full[kChunk >> kPageBits];
        Chunk() { std::memset (d, 0, sizeof (d)); for (auto& f : full) f.store (0, std::memory_order_relaxed); }
    };

    TrackState() : peaks (new std::atomic<float>[kBuckets]), audio (new std::atomic<Chunk*>[kChunks])
    {
        for (int i = 0; i < kBuckets; ++i) peaks[(size_t) i].store (-1.0f);   // -1 = henüz duyulmadı
        for (int i = 0; i < kChunks; ++i) audio[(size_t) i].store (nullptr);
    }
    ~TrackState() { for (int i = 0; i < kChunks; ++i) delete audio[(size_t) i].exchange (nullptr); }

    Chunk* chunk (juce::int64 ci, bool create)
    {
        if (ci < 0 || ci >= kChunks) return nullptr;
        auto* c = audio[(size_t) ci].load (std::memory_order_acquire);
        if (c != nullptr || ! create) return c;
        auto* n = new Chunk();   // shortcut: çoğu zaman worker önceden ayırır; seek sonrası audio thread'de ayırabilir, glitch olursa worker'a taşı
        if (audio[(size_t) ci].compare_exchange_strong (c, n, std::memory_order_acq_rel)) return n;
        delete n;
        return c;
    }
    void putAudio (juce::int64 pos, float x)   // audio thread
    {
        if (auto* c = chunk (pos >> kChunkBits, true))
            c->d[pos & (kChunk - 1)] = (std::int16_t) juce::roundToInt (juce::jlimit (-1.f, 1.f, x) * 32767.f);
    }
    void markPage (juce::int64 lastSample)   // audio thread: sayfanın son örneği, sayfa baştan sona aynı oynatmada yazıldı
    {
        if (auto* c = chunk (lastSample >> kChunkBits, false))
            c->full[(lastSample & (kChunk - 1)) >> kPageBits].store (1, std::memory_order_release);
    }
    bool readAudio (juce::int64 pos, juce::int64 n, float* dst) const   // false: bu aralık hiç duyulmamış
    {
        for (juce::int64 i = 0; i < n; ++i)
        {
            const auto p = pos + i;
            if (p < 0 || p >> kChunkBits >= kChunks) return false;
            auto* c = audio[(size_t) (p >> kChunkBits)].load (std::memory_order_acquire);
            if (c == nullptr) return false;
            dst[i] = (float) c->d[p & (kChunk - 1)] * (1.f / 32767.f);
        }
        return true;
    }
    bool captured (juce::int64 pos, juce::int64 n) const   // aralıktaki tüm sayfalar baştan sona duyulmuş mu
    {
        if (pos < 0 || n <= 0) return false;
        for (auto p = pos >> kPageBits; p <= (pos + n - 1) >> kPageBits; ++p)
        {
            const auto ci = (p << kPageBits) >> kChunkBits;
            if (ci >= kChunks) return false;
            auto* c = audio[(size_t) ci].load (std::memory_order_acquire);
            if (c == nullptr || c->full[p & ((kChunk >> kPageBits) - 1)].load (std::memory_order_acquire) == 0) return false;
        }
        return true;
    }
    bool capturedSec (double t0, double t1) const   // UI için, saniye cinsinden
    {
        const double r = rate.load();
        return r > 0.0 && captured ((juce::int64) std::llround (t0 * r), juce::jmax<juce::int64> (1, (juce::int64) std::llround ((t1 - t0) * r)));
    }
    void resetAudio()   // sample rate değişti: ses geçersiz, bellek serbest bırakılmaz (UI aynı anda okuyor olabilir)
    {
        for (int i = 0; i < kChunks; ++i)
            if (auto* c = audio[(size_t) i].load())
            {
                std::memset (c->d, 0, sizeof (c->d));
                for (auto& f : c->full) f.store (0);
            }
    }
    void setAudioRate (double r) { if (audioSr != 0.0 && audioSr != r) resetAudio(); audioSr = r; rate = r; }

    juce::String trackId = juce::Uuid().toString();   // disk önbelleği anahtarı, proje durumunda saklanır
    double audioSr = 0.0;                             // önbellekteki sesin sample rate'i (workLock altında)
    std::atomic<double> rate { 0.0 };                 // audioSr'nin UI için okunabilir kopyası
    std::atomic<bool> dirty { false }, calib { false };
    std::atomic<double> hostBpm { 0.0 };              // 0 = host vermiyor (son bilinen değer projede saklanır)

    // Editör kapanıp açılınca / proje yeniden açılınca kaybolmasın diye editörün değil track'in durumu (sadece message thread)
    struct Ui { double viewStart = 0.0, pps = 80.0; int selId = -1; std::weak_ptr<TrackState> selTrack; } ui;

    juce::String name;
    std::weak_ptr<TrackState> parent;       // bus girişi (sidechain) lane'i ise: bağlı olduğu plugin instance'ının ana track'i
    std::atomic<bool> hidden { false };     // kullanılmayan bus girişi lane'i listede görünmez
    juce::String displayName() const { auto p = parent.lock(); return p != nullptr ? p->name + TR (" › ") + name : name; }
    std::atomic<int> readyIds[32] {};   // hazır (render edilmiş) reverse reverb / stutter efekt id'leri
    void setReady (int id, bool on)
    {
        for (auto& r : readyIds) { int v = r.load(); if (v == id) { if (! on) r.store (0); return; } }
        if (on) for (auto& r : readyIds) { int z = 0; if (r.compare_exchange_strong (z, id)) return; }
    }
    bool isReady (int id) const { for (auto& r : readyIds) if (r.load() == id) return true; return false; }

    std::atomic<bool> alive { true }, playing { false };
    std::atomic<juce::uint32> blockMs { 0 };   // son process çağrısı: host durunca process çağırmayabilir
    std::atomic<double> playTime { 0.0 };      // son bloğun başlangıç konumu (sn)
    std::atomic<double> playWall { 0.0 };      // o bloğun işlendiği duvar saati (sn, hi-res)
    bool isPlaying() const { return playing.load() && juce::Time::getMillisecondCounter() - blockMs.load() < 300; }

    std::unique_ptr<std::atomic<float>[]> peaks;
    std::unique_ptr<std::atomic<Chunk*>[]> audio;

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

    void add (const std::shared_ptr<TrackState>& t, const juce::String& nm = {})
    {
        const juce::ScopedLock l (cs);
        t->name = nm.isEmpty() ? "Vokal " + juce::String (++counter) : nm;
        tracks.push_back (t);
    }
    std::vector<std::shared_ptr<TrackState>> list (bool includeHidden = false)
    {
        const juce::ScopedLock l (cs);
        std::vector<std::shared_ptr<TrackState>> out;
        for (auto it = tracks.begin(); it != tracks.end();)
        {
            auto s = it->lock();
            if (s == nullptr || ! s->alive) { it = tracks.erase (it); continue; }
            if (includeHidden || ! s->hidden) out.push_back (s);
            ++it;
        }
        return out;
    }

private:
    juce::CriticalSection cs;
    std::vector<std::weak_ptr<TrackState>> tracks;
    int counter = 0;
};

// Host'u MIDI Machine Control (MMC) ile yönetmek için: VST3 host'a konum / transport komutu veremez, MMC verir.
// loopMIDI portu -> Studio One: Seçenekler > Harici Cihazlar > Ekle > PreSonus > MMC, "Receive From" = bu port.
// Kullanılan komutlar: Locate (atla), Play, Stop. Hepsi plugin içinden: ruler'a tık, boşluk tuşu, otomatik kaynak taraması, döngü.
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
    bool play() { return command (0x02); }
    bool stop() { return command (0x01); }

private:
    mutable juce::CriticalSection cs;
    std::unique_ptr<juce::MidiOutput> out;
    juce::String cur;
};
