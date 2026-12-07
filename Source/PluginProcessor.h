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

// Stereo: iki kanal birlikte reset edilir, faz/pencere aynı -> cos/floor bir kez. 2. tap penceresi = 0.5 + 0.5 cos(2π faz) (aynı eğri, cos tekrarı yok)
inline void pitchShift2 (PitchShifter& a, PitchShifter& b, float x0, float x1, float inc, float win, float& y0, float& y1)
{
    const int m = (int) a.buf.size() - 1;
    a.buf[(size_t) a.w] = x0; b.buf[(size_t) a.w] = x1;
    a.phase += inc;
    a.phase -= std::floor (a.phase);
    const float c = std::cos (juce::MathConstants<float>::twoPi * a.phase);
    y0 = y1 = 0.f;
    for (int k = 0; k < 2; ++k)
    {
        float ph = a.phase + 0.5f * (float) k;
        if (ph >= 1.f) ph -= 1.f;
        const float rp = (float) a.w - ph * win;
        const int i0 = (int) std::floor (rp);
        const float fr = rp - (float) i0;
        const float g = k == 0 ? 0.5f - 0.5f * c : 0.5f + 0.5f * c;
        const size_t p0 = (size_t) (i0 & m), p1 = (size_t) ((i0 + 1) & m);
        y0 += (a.buf[p0] + (a.buf[p1] - a.buf[p0]) * fr) * g;
        y1 += (b.buf[p0] + (b.buf[p1] - b.buf[p0]) * fr) * g;
    }
    a.w = (a.w + 1) & m;
    b.w = a.w; b.phase = a.phase;
}

struct Biquad   // 2. derece alçak / yüksek geçiren (Butterworth)
{
    float b0 = 1.f, b1 = 0.f, b2 = 0.f, a1 = 0.f, a2 = 0.f, z1 = 0.f, z2 = 0.f;
    void reset() { z1 = z2 = 0.f; }
    void flat() { b0 = 1.f; b1 = b2 = a1 = a2 = 0.f; }
    void set (bool hp, double fc, double sr)
    {
        const double w = juce::MathConstants<double>::twoPi * fc / sr, c = std::cos (w), al = std::sin (w) / (2.0 * 0.7071), a0 = 1.0 + al;
        const double n0 = hp ? (1.0 + c) * 0.5 : (1.0 - c) * 0.5, n1 = hp ? -(1.0 + c) : 1.0 - c;
        b0 = (float) (n0 / a0); b1 = (float) (n1 / a0); b2 = b0; a1 = (float) (-2.0 * c / a0); a2 = (float) ((1.0 - al) / a0);
    }
    void setPeak (double fc, double q, double gainDb, double sr)   // RBJ peaking EQ
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = juce::MathConstants<double>::twoPi * fc / sr, c = std::cos (w), al = std::sin (w) / (2.0 * q), a0 = 1.0 + al / A;
        b0 = (float) ((1.0 + al * A) / a0); b1 = (float) (-2.0 * c / a0); b2 = (float) ((1.0 - al * A) / a0); a1 = b1; a2 = (float) ((1.0 - al / A) / a0);
    }
    float process (float x) { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

// Telefon efekti, 4 karakter (Effect::mode): 0 PHONE, 1 RADIO, 2 WALKIE-TALKIE, 3 AMPLIFIER. Kanal başına bir zincir:
// 2x yüksek geçiren, 2 tepe EQ, 2x alçak geçiren, asimetrik satürasyon (tanh), isteğe bağlı örnek tut-bırak (dijital hat) / bit azaltma / tıslama, son alçak geçiren.
//   PHONE: 320 Hz - 3.3 kHz, 1.4 kHz ahize tepesi, karbon mikrofon satürasyonu, 8 kHz hat
//   RADIO: AM radyo, 220 Hz - 4.8 kHz, 2.2 kHz tepe, yumuşak satürasyon, hafif tıslama
//   WALKIE: 450 Hz - 2.8 kHz, sert kırpma, 6 kHz hat + 6 bit, belirgin tıslama
//   AMP: kabin benzetimi, 110 Hz - 5.2 kHz, 110 Hz gövde + 3.2 kHz presence, ağır overdrive
struct PhoneChain
{
    Biquad hp1, hp2, pk, pk2, lp1, lp2, post;
    float hold = 0.f, hph = 0.f, step = 1.f, drive = 2.6f, bias = 0.18f, tb = 0.f, make = 0.95f, levels = 0.f, noiseAmt = 0.f, nz = 0.f;
    std::uint32_t seed = 2463534242u;
    int mode = -1;
    double sr = 44100.0;
    void prepare (double s)
    {
        sr = s; mode = -1;
        seed = 2463534242u ^ (std::uint32_t) (reinterpret_cast<std::uintptr_t> (this) >> 4);
        if (seed == 0) seed = 1u;
        setMode (0);
    }
    void setMode (int m)
    {
        m = juce::jlimit (0, 3, m);
        if (m == mode) return;
        mode = m;
        pk2.flat();
        levels = 0.f; noiseAmt = 0.f; step = 1.f;
        switch (m)
        {
            case 1:   // radio
                hp1.set (true, 220.0, sr); hp2.set (true, 220.0, sr); pk.setPeak (2200.0, 0.8, 4.0, sr);
                lp1.set (false, 4800.0, sr); lp2.set (false, 4800.0, sr); post.set (false, 5200.0, sr);
                drive = 1.6f; bias = 0.05f; make = 1.0f; noiseAmt = 0.006f;
                break;
            case 2:   // walkie-talkie
                hp1.set (true, 450.0, sr); hp2.set (true, 450.0, sr); pk.setPeak (1800.0, 1.2, 6.0, sr);
                lp1.set (false, 2800.0, sr); lp2.set (false, 2800.0, sr); post.set (false, 3000.0, sr);
                drive = 7.0f; bias = 0.0f; make = 0.85f; noiseAmt = 0.012f; levels = 48.f;
                step = (float) juce::jmin (1.0, 6000.0 / sr);
                break;
            case 3:   // amplifier
                hp1.set (true, 110.0, sr); hp2.set (true, 110.0, sr); pk.setPeak (110.0, 1.2, 4.0, sr); pk2.setPeak (3200.0, 1.0, 4.0, sr);
                lp1.set (false, 5200.0, sr); lp2.set (false, 5200.0, sr); post.set (false, 6500.0, sr);
                drive = 5.0f; bias = 0.1f; make = 0.6f;
                break;
            default:  // phone
                hp1.set (true, 320.0, sr); hp2.set (true, 320.0, sr); pk.setPeak (1400.0, 0.9, 5.0, sr);
                lp1.set (false, 3300.0, sr); lp2.set (false, 3300.0, sr); post.set (false, 3600.0, sr);
                drive = 2.6f; bias = 0.18f; make = 0.95f;
                step = (float) juce::jmin (1.0, 8000.0 / sr);
                break;
        }
        tb = std::tanh (bias);
    }
    void reset() { hp1.reset(); hp2.reset(); pk.reset(); pk2.reset(); lp1.reset(); lp2.reset(); post.reset(); hold = hph = nz = 0.f; }
    float process (float x)
    {
        float y = lp2.process (lp1.process (pk2.process (pk.process (hp2.process (hp1.process (x))))));
        y = std::tanh (drive * y + bias) - tb;   // bias: çift harmonik (mikrofon / lamba karakteri)
        if (step < 1.f)
        {
            hph += step;
            if (hph >= 1.f) { hph -= 1.f; hold = y; }   // tut-bırak
            y = hold;
        }
        if (levels > 0.f) y = std::round (y * levels) / levels;
        if (noiseAmt > 0.f)
        {
            seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
            nz += 0.35f * (((float) (seed & 0xffff) * (1.f / 32768.f) - 1.f) - nz);
            y += nz * noiseAmt;
        }
        return post.process (y) * make;
    }
};

#include "FxExtra.h"

// Efektin kendi sesine uygulanan FAN (kesik kesik tremolo), SEVİYE ve PAN otomasyonu. a / len: sesin başlangıcı / uzunluğu (örnek)
struct Mod
{
    const Effect* e = nullptr;
    double a = 0.0, len = 1.0, cyc = 1.0, edge = 0.0;   // cyc: FAN döngüsü (örnek), edge: kenar yumuşatma (döngü oranı)
    bool fan = false, pan = false, lvl = false;
    double fiN = 0.0, foN = 0.0;   // fade-in / fade-out (örnek)
    double repLen = 0.0, repN = 0.0, repEnd = 0.0;   // Stutter: tekrar aralığı / tekrardaki ses uzunluğu / son tekrarın sonu (örnek). >0: fade her tekrara ayrı uygulanır
    double invCyc = 1.0, invEdge = 0.0, invLen = 1.0, invFi = 0.0, invFo = 0.0;   // bölme yerine çarpma
    bool panCurve = false;         // pan eğrisi yoksa kazanç sabit: make() içinde bir kez hesaplanır
    float pgl = 1.f, pgr = 1.f;
    float wetBase = 1.f, fanComp = 1.f;   // DRY/WET, FAN otomatik kazancı
    bool wetCurve = false;
    bool autoDepth = false, autoSmooth = false;   // FAN derinliği / yumuşatma otomasyonlu: örnek başına hesaplanır
    double sr = 44100.0;

    static Mod make (const Effect& e, double a, double len, double bpm, double sr)
    {
        Mod m;
        m.e = &e; m.a = a; m.len = juce::jmax (1.0, len);
        m.fan = e.fan; m.pan = hasPan (e) || e.panPos != 0.f; m.lvl = hasLvl (e);
        m.fiN = e.fadeIn * sr; m.foN = e.fadeOut * sr;
        m.panCurve = hasPan (e);
        if (e.type == Stutter)   // fade pencerenin başına / sonuna değil, stutter'ın ürettiği her tekrara
        {
            m.repLen = juce::jmax (1.0, stutterSlice (e.div, bpm) * sr);
            m.repN = juce::jmax (1.0, juce::jmin (e.length, stutterSlice (e.div, bpm)) * sr);
            m.repEnd = m.repLen * stutterReps (e, bpm);
            m.fiN = juce::jmin (m.fiN, m.repN); m.foN = juce::jmin (m.foN, m.repN - m.fiN);
        }
        m.invFi = m.fiN > 0.0 ? 1.0 / m.fiN : 0.0; m.invFo = m.foN > 0.0 ? 1.0 / m.foN : 0.0; m.invLen = 1.0 / m.len;
        if (m.pan && ! m.panCurve) panGains (e.pan, 0.0, e.panPos, m.pgl, m.pgr);
        m.cyc = juce::jmax (1.0, stutterSlice (e.fanDiv, bpm) * sr);   // 1 döngü = bir nota süresi
        m.edge = juce::jlimit (1e-6, 0.5, juce::jmax (0.001, (double) e.fanSmooth * 0.001) * sr / m.cyc);   // Yumuşat (ms), en az 1 ms (tıkırtı olmasın), en çok yarım döngü
        m.sr = sr; m.autoDepth = e.fan && hasCurve (e, 3); m.autoSmooth = e.fan && hasCurve (e, 8);
        m.wetBase = e.wet; m.wetCurve = hasWet (e);
        m.fanComp = e.fan ? fanAutoGain (e.fanDepth, m.edge) : 1.f;
        m.invCyc = 1.0 / m.cyc; m.invEdge = 1.0 / juce::jmax (1e-9, m.edge);
        return m;
    }
    float wet (juce::int64 t) const { return wetCurve ? wetGain (e->wc, wetBase, ((double) t - a) * invLen) : wetBase; }
    void apply (juce::int64 t, float* s) const
    {
        if (fiN > 0.0 || foN > 0.0)
        {
            double x = (double) t - a, L = len;
            bool on = true;
            if (repLen > 0.0)   // Stutter: tekrar içindeki konum; boşluk / reverb kuyruğu fade'e girmez
            {
                on = x >= 0.0 && x < repEnd;
                x = std::fmod (x, repLen); L = repN;
            }
            if (on)
            {
                float g = 1.f;
                if (fiN > 0.0) g *= fadeShape ((float) juce::jlimit (0.0, 1.0, x * invFi), e->fadeInC);
                if (foN > 0.0) g *= fadeShape ((float) juce::jlimit (0.0, 1.0, (L - x) * invFo), e->fadeOutC);
                s[0] *= g; s[1] *= g;
            }
        }
        if (fan)
        {
            const double c = ((double) t - a) * invCyc, ph = c - (c >= 0.0 ? (double) (juce::int64) c : std::floor (c));   // ph = fanGain ile aynı
            float depth = e->fanDepth, comp = fanComp;
            double ie = invEdge;
            if (autoDepth || autoSmooth)   // otomasyon: derinlik / yumuşatma o anki değerle, otomatik kazanç yeniden hesaplanır
            {
                const double x = ((double) t - a) * invLen;
                double ed = edge;
                if (autoDepth) depth = juce::jlimit (0.f, 1.f, autoKnob (*e, 3, x));
                if (autoSmooth) { ed = juce::jlimit (1e-6, 0.5, juce::jmax (0.001, (double) autoKnob (*e, 8, x) * 0.001) * sr / cyc); ie = 1.0 / ed; }
                comp = fanAutoGain (depth, ed);
            }
            const float open = ph < 0.5 ? (float) juce::jmin (1.0, ph * ie) : (float) juce::jmax (0.0, 1.0 - (ph - 0.5) * ie);   // fanGain ile aynı
            const float g = (1.f - depth * (1.f - open)) * comp;   // otomatik kazanç: ortalama seviye korunur
            s[0] *= g; s[1] *= g;
        }
        if (lvl) { const float g = lvlGain (e->lvl, ((double) t - a) * invLen); s[0] *= g; s[1] *= g; }
        if (pan)
        {
            if (! panCurve) { s[0] *= pgl; s[1] *= pgr; }
            else { float gl, gr; panGains (e->pan, ((double) t - a) * invLen, e->panPos, gl, gr); s[0] *= gl; s[1] *= gr; }
        }
    }
};

constexpr int kAux = 0;   // bus lane'leri kapalı (çalışmıyordu, instance başına 8 fazladan TrackState + ring ayırıyordu). >0 yapılırsa eski davranış geri gelir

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
    double getTailLengthSeconds() const override { return 1.5; }   // reverb'li stutter kuyruğu; host (Plugin Nap) plugin'i hemen uyutmasın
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
        float a = 0.f;              // reverse reverb: oda, stutter: tekrar sayısı, harmony: ses sayısı
        int div = 0;
        double bpm = 0.0;
        float rv = 0.f;             // stutter: reverb miktarı. reverse reverb: kuyruk (0..1). harmony: width (0..1)
        float b = 0.f;              // harmony: humanize (0..1)
        bool operator== (const Key& o) const { return type == o.type && s == o.s && n == o.n && a == o.a && div == o.div && bpm == o.bpm && rv == o.rv && b == o.b; }
    };
    struct Prep { int id = -1; Key key; juce::int64 t0 = 0; juce::uint64 srcHash = 0; std::vector<float> d[2]; };
    using PrepSet = std::vector<std::shared_ptr<const Prep>>;

    struct Worker : juce::Thread
    {
        explicit Worker (MadenciProcessor& o) : juce::Thread ("MADENCI worker"), owner (o) {}
        void run() override { owner.work (*this); }
        MadenciProcessor& owner;
    };
    struct Grp { float g[2] = { 0.f, 0.f }; bool wr = false; };   // bir ana efektin o örnekteki ürettiği ses; alt efektler bunu değiştirir. wr: halka tamponuna yazılır (alt Delay / Tape Stop okur)
    struct Play { const Prep* p; float gain; Mod mod; int gi = -1; };   // gi: alt efekt grubu (ana efektin ürettiği ses), -1 = alt efekti yok
    struct Live { const Effect* e; Mod mod; juce::int64 a, b, d = 0, sa = 0, sn = 0; int reps = 0; juce::int64 s0 = 0, s1 = 0; float g[8] = {}; float ratio = 1.f; bool pp = false;
                  bool aPitch = false, aReps = false, aPP = false, aDark = false; float rel = 0.f; int gi = -1; bool sub = false; bool aMode = false; int pm = 0; bool aScale = false; int bands = 16; };   // aMode: Telefon modunun otomasyonu var, pm: Telefon modu. sub: alt efekt, kuru ses yerine grubun sesini (Grp::g) işler   // a*: o kontrolün otomasyonu var (örnek başına hesaplanır). rel: Tape Stop geri açılma (ms)   // bu blokta çalabilecek Kalın Ses / Tape Stop / Fan / Delay / Telefon (a..b örnek aralığı). Delay: d aralık, sa / sn kaynak bölge, reps yankı sayısı

    struct FxGroup { size_t first, last; juce::int64 lo, hi; };
    struct FxIndex
    {
        std::shared_ptr<const std::vector<Effect>> fx;   // indeksin kurulduğu liste (adres yeniden kullanımına karşı referans tutulur)
        double bpm = -1.0, sr = 0.0;
        bool ok = false;                                 // false: grup sayısı kapasiteyi aştı, tam tarama
        std::vector<FxGroup> g;
        std::vector<int> byLo;                           // grup numaraları lo'ya göre sıralı
        std::vector<juce::int64> maxHi;                  // byLo sırasında hi'nin kümülatif en büyüğü
    };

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
        PhoneChain phn[2];
        std::vector<Grp> grp;
        std::vector<float> sring[2];   // ana efektin ürettiği sesin geçmişi (alt Delay / Tape Stop buradan okur)
        PitchShifter sps[2]; PhoneChain sphn[2]; Biquad sdk1[2], sdk2[2];   // alt efektlerin kendi durumu: ana efektinkilerle çakışmasın
        int sthickId = -1;
        bool sphoneOn = false, sdarkOn = false;
        struct XFx { WideChain wid; BurnChain brn[2]; struct Vocoder voc; bool on[3] = { false, false, false }; } xfx[2];   // Wider / Burn / Vocoder durumu: 0 ana efekt, 1 alt efekt
        Biquad dk1[2], dk2[2];   // Delay karanlık ses (2x alçak geçiren)
        bool phoneOn = false, darkOn = false;
        juce::SpinLock swLock;
        std::shared_ptr<const PrepSet> swPub = std::make_shared<PrepSet>(), swCur = swPub;
        std::vector<std::shared_ptr<const PrepSet>> retired;   // eski set'in son referansı audio thread'de düşmesin
        std::atomic<int> refreshTick { 0 };
        std::atomic<juce::int64> head { -1 }, runStartA { 0 };   // ring: son yazılan ham örnek / bu oynatmanın ilk örneği (worker ring'i buna göre okur)
        int lastTick = 0, lastScan = 0;
        std::unordered_map<int, juce::uint64> keyHash;   // detectKeys: efekt id -> son çözümlenen kaynağın özeti (worker)
        // Zaman indeksi: efekt listesi ana efekt + alt efektlerinden oluşan gruplara bölünür, her grubun etkili olabileceği [lo, hi) örnek aralığı tutulur.
        // Blokta yalnızca o bloğun aralığına değen gruplar taranır (liste / bpm / sr değişince yeniden kurulur).
        // İndeks worker'da kurulur (buildFxIndex), swLock'taki hazırlıklar gibi yayınlanır; audio thread yalnızca okur.
        std::vector<int> cand;                  // bu blokta taranacak gruplar (liste sırasıyla), kapasitesi önceden ayrılır
        juce::SpinLock idxLock;
        std::shared_ptr<const FxIndex> idxPub, idxCur;   // idxCur: audio thread'in kullandığı
        std::vector<std::shared_ptr<const FxIndex>> idxRetired;   // worker: audio thread bırakana kadar son referans burada kalır
        juce::SpinLock fxLock;
        std::vector<std::shared_ptr<const std::vector<Effect>>> fxRetired;   // eski efekt listelerinin son referansı audio thread'de düşmesin (worker boşaltır)
        juce::int64 curBucket = -1;
        float curPeak = 0.f;
        bool curPartial = false;   // dilim ortasında başlayan (başı duyulmadı) dilim: sessizlik sayılmaz
        bool heard = false;        // bu oynatmada ses duyuldu mu (baştaki sessizlik = host seek / PDC dolumu, waveform silinmez)
        int silRun = 0;            // üst üste biten sessiz dilim sayısı (waveform silmek için kHyst'e ulaşmalı)
        int firstCh = 0, nCh = 0;
        std::atomic<bool> active { false };
    };
    std::unique_ptr<Lane> lanes[1 + kAux];

    double sr = 44100.0, bpmHost = 0.0;
    juce::int64 srI = 44100, expectedPos = 0, internalPos = 0, runStart = 0;
    juce::int64 Ld = 0;   // bildirilen gecikme (örnek) = kLookSec
    bool hasExpected = false, hostNamed = false;
    std::atomic<bool> ringsReady { false };   // ring / DSP buffer'lar ayrıldı (master'da ayrılmaz)
    void allocDsp();
    std::atomic<bool> isMaster { false };   // master bus'a atıldı: yok sayılır
    int clickLeft = 0, clickLen = 1;
    std::uint32_t napSeed = 2463534242u;

    juce::CriticalSection workLock;                         // sr / önbellek: worker ile prepareToPlay / setState arasında
    std::atomic<juce::uint32> lastPlayMs { 0 };
    std::atomic<juce::int64> playPos { 0 };
    juce::int64 notifiedChunk = -1;   // audio thread: worker'ı en son uyandırdığı chunk
    Worker worker { *this };

    Key keyOf (const Effect&, double bpm) const;
    struct LiveSpan { juce::int64 a, b, dd = 0, sa = 0, sn = 0; int rr = 0; };
    LiveSpan liveSpan (const Effect&, bool sub, juce::int64 ca, juce::int64 cb, double bpm) const;   // canlı efektin aktif aralığı (processBlock + indeks ortak)
    static constexpr size_t kFxIdxCap = 4096;
    std::shared_ptr<const FxIndex> buildFxIndex (const std::shared_ptr<const std::vector<Effect>>&, double bpm);   // worker
    void queryFx (Lane&, const FxIndex&, juce::int64 qs, juce::int64 qe);   // [qs, qe) aralığına değen grupları L.cand'e (liste sırasıyla) yazar
    bool useFxIndex (const Lane& L, double bpm) const { return L.idxCur != nullptr && L.idxCur->ok && L.idxCur->fx == L.fx && L.idxCur->bpm == bpm && L.idxCur->sr == sr; }   // değilse tam tarama (indeks henüz gelmedi / eski)
    int stutterTail (const Key&) const;
    juce::int64 prepBefore (const Key&) const;   // hazırlığın efekt başlangıcından önce çaldığı süre (örnek)
    juce::int64 prepAfter (const Key&) const;    // başlangıçtan sonra çaldığı süre (örnek)
    void resetDsp();
    void work (juce::Thread&);
    void refreshPreps (Lane&);
    void detectKeys (Lane&);
    void publishFxIndex (Lane&);
    bool readSrc (Lane&, juce::int64 s, juce::int64 n, float* dst);   // ring'den mono kaynak (worker)
    std::shared_ptr<const Prep> renderSwell (Lane&, const Effect&, const Key&, const std::shared_ptr<const Prep>& old);
    std::shared_ptr<const Prep> renderStutter (Lane&, const Effect&, const Key&, const std::shared_ptr<const Prep>& old);
    std::shared_ptr<const Prep> renderHarmony (Lane&, const Effect&, const Key&, const std::shared_ptr<const Prep>& old);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MadenciProcessor)
};