#pragma once
#include "Shared.h"

struct PitchShifter
{
    std::vector<float> buf;
    int w = 0;
    float phase = 0.f;

    void reset() { std::fill (buf.begin(), buf.end(), 0.f); w = 0; phase = 0.f; }

    // iki tap'li, çapraz geçişli delay-line pitch shifter
    float process (float x, float ratio, float win)
    {
        const int m = (int) buf.size() - 1;
        buf[(size_t) w] = x;
        phase += (1.f - ratio) / win;
        phase -= std::floor (phase);
        float out = 0.f;
        for (int k = 0; k < 2; ++k)
        {
            float ph = phase + 0.5f * (float) k;
            if (ph >= 1.f) ph -= 1.f;
            const float rp = (float) w - ph * win;
            const int i0 = (int) std::floor (rp);
            const float fr = rp - (float) i0;
            const float a = buf[(size_t) (i0 & m)], b = buf[(size_t) ((i0 + 1) & m)];
            out += (a + (b - a) * fr) * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * ph));
        }
        w = (w + 1) & m;
        return out;
    }
};

struct Biquad   // 2. derece alçak / yüksek geçiren (Butterworth)
{
    float b0 = 1.f, b1 = 0.f, b2 = 0.f, a1 = 0.f, a2 = 0.f, z1 = 0.f, z2 = 0.f;
    void reset() { z1 = z2 = 0.f; }
    void set (bool hp, double fc, double sr)
    {
        const double w = juce::MathConstants<double>::twoPi * fc / sr, c = std::cos (w), al = std::sin (w) / (2.0 * 0.7071), a0 = 1.0 + al;
        const double n0 = hp ? (1.0 + c) * 0.5 : (1.0 - c) * 0.5, n1 = hp ? -(1.0 + c) : 1.0 - c;
        b0 = (float) (n0 / a0); b1 = (float) (n1 / a0); b2 = b0; a1 = (float) (-2.0 * c / a0); a2 = (float) ((1.0 - al) / a0);
    }
    float process (float x) { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

// Efektin kendi sesine uygulanan FAN (kesik kesik tremolo), SEVİYE ve PAN otomasyonu. a / len: sesin başlangıcı / uzunluğu (örnek)
struct Mod
{
    const Effect* e = nullptr;
    double a = 0.0, len = 1.0, cyc = 1.0, edge = 0.0;   // cyc: FAN döngüsü (örnek), edge: kenar yumuşatma (döngü oranı)
    bool fan = false, pan = false, lvl = false;
    double fiN = 0.0, foN = 0.0;   // fade-in / fade-out (örnek)

    static Mod make (const Effect& e, double a, double len, double bpm, double sr)
    {
        Mod m;
        m.e = &e; m.a = a; m.len = juce::jmax (1.0, len);
        m.fan = e.fan; m.pan = hasPan (e) || e.panPos != 0.f; m.lvl = hasLvl (e);
        m.fiN = e.fadeIn * sr; m.foN = e.fadeOut * sr;
        m.cyc = juce::jmax (1.0, stutterSlice (e.fanDiv, bpm) * sr);   // 1 döngü = bir nota süresi
        m.edge = juce::jmin (0.25, 0.002 * sr / m.cyc);
        return m;
    }
    void apply (juce::int64 t, float* s) const
    {
        if (fiN > 0.0 || foN > 0.0)
        {
            const double x = (double) t - a;
            float g = 1.f;
            if (fiN > 0.0) g *= (float) juce::jlimit (0.0, 1.0, x / fiN);
            if (foN > 0.0) g *= (float) juce::jlimit (0.0, 1.0, (len - x) / foN);
            s[0] *= g; s[1] *= g;
        }
        if (fan) { const float g = fanGain (((double) t - a) / cyc, e->fanDepth, edge); s[0] *= g; s[1] *= g; }
        if (lvl) { const float g = lvlGain (e->lvl, ((double) t - a) / len); s[0] *= g; s[1] *= g; }
        if (pan) { float gl, gr; panGains (e->pan, ((double) t - a) / len, e->panPos, gl, gr); s[0] *= gl; s[1] *= gr; }
    }
};

constexpr int kAux = 8;   // bus desteği: her biri ayrı lane olan ek (sidechain) girişler

class MadenciProcessor : public juce::AudioProcessor
{
public:
    MadenciProcessor();
    ~MadenciProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    void updateTrackProperties (const TrackProperties&) override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "MADENCI"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    std::shared_ptr<TrackState> state;
    static BusesProperties makeBuses();

    // Test / araç: worker'ı beklemeden hazırlıkları şimdi üret (workLock altında)
    void refreshNow() { const juce::ScopedLock l (workLock); for (auto& L : lanes) refreshPreps (*L); }

private:
    // Reverse reverb swell'i ve stutter tekrarları arka plan thread'inde, track'in önbelleğindeki (diske de yazılan) kaynak sesten
    // ÖNCEDEN üretilir; çalma sırasında audio thread sadece okur. Kaynak yakalandıysa (tarama / önceki oynatma) ilk dinlemede de doğru çalar.
    // Efektin konumu / uzunluğu / ayarı değiştiyse eski hazırlık ASLA çalınmaz (Key eşleşmezse susar), ~25 ms içinde yenisi gelir.
    struct Key
    {
        int type = -1;
        juce::int64 s = 0, n = 0;   // kaynak başlangıcı / uzunluğu (örnek)
        float a = 0.f;              // reverse reverb: oda, stutter: tekrar sayısı
        int div = 0;
        double bpm = 0.0;
        bool operator== (const Key& o) const { return type == o.type && s == o.s && n == o.n && a == o.a && div == o.div && bpm == o.bpm; }
    };
    struct Prep { int id = -1; Key key; juce::int64 t0 = 0; std::vector<float> d[2]; };
    using PrepSet = std::vector<std::shared_ptr<const Prep>>;

    struct Worker : juce::Thread
    {
        explicit Worker (MadenciProcessor& o) : juce::Thread ("MADENCI worker"), owner (o) {}
        void run() override { owner.work (*this); }
        MadenciProcessor& owner;
    };
    struct Play { const Prep* p; float gain; Mod mod; };
    struct Live { const Effect* e; Mod mod; juce::int64 a, b, d = 0, sa = 0, sn = 0; int reps = 0; };   // bu blokta çalabilecek Kalın Ses / Tape Stop / Fan / Delay / Telefon (a..b örnek aralığı). Delay: d aralık, sa / sn kaynak bölge, reps yankı sayısı

    // Bir lane = bir ses kaynağı + kendi efektleri. Lane 0: ana giriş. Lane 1..kAux: bus'a bağlı her kanalın ayrı girişi
    // (sidechain). Ek lane'lerin efektleri ana çıkışa EKLENİR (reverse reverb / stutter / kalın ses zaten toplamsal).
    struct Lane
    {
        std::shared_ptr<TrackState> state;
        std::shared_ptr<const std::vector<Effect>> fx;
        PitchShifter ps[2];
        int thickId = -1;
        std::vector<Play> plays;
        std::vector<Live> live;
        std::vector<float> ring[2];   // Tape Stop: giriş geçmişi (mutlak örnek konumuyla indekslenir)
        juce::int64 ringMask = 0;
        Biquad ph[2], pl1[2], pl2[2], dk1[2], dk2[2];   // Telefon bandı (yüksek + 2x alçak geçiren), Delay karanlık ses (2x alçak geçiren)
        bool phoneOn = false, darkOn = false;
        juce::SpinLock swLock;
        std::shared_ptr<const PrepSet> swPub = std::make_shared<PrepSet>(), swCur = swPub;
        std::vector<std::shared_ptr<const PrepSet>> retired;   // eski set'in son referansı audio thread'de düşmesin
        std::atomic<int> refreshTick { 0 };
        int lastTick = 0;
        juce::int64 curBucket = -1;
        float curPeak = 0.f;
        int firstCh = 0, nCh = 0;
        std::atomic<bool> active { false };
    };
    std::unique_ptr<Lane> lanes[1 + kAux];

    double sr = 44100.0, bpmHost = 0.0;
    juce::int64 srI = 44100, expectedPos = 0, internalPos = 0, runStart = 0;
    bool hasExpected = false, hostNamed = false;
    int clickLeft = 0, clickLen = 1;

    juce::CriticalSection workLock;                         // sr / önbellek: worker ile prepareToPlay / setState arasında
    std::atomic<juce::uint32> lastPlayMs { 0 };
    std::atomic<juce::int64> playPos { 0 };
    Worker worker { *this };

    Key keyOf (const Effect&, double bpm) const;
    void resetDsp();
    void work (juce::Thread&);
    void refreshPreps (Lane&);
    std::shared_ptr<const Prep> renderSwell (Lane&, const Effect&, const Key&);
    std::shared_ptr<const Prep> renderStutter (Lane&, const Effect&, const Key&);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MadenciProcessor)
};
