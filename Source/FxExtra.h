#pragma once
// Wider / Burn / Vocoder DSP. PluginProcessor.h, Biquad ve PhoneChain'den sonra include eder.
// Üçü de kanal çifti (L / R) alır, sadece audio thread'de çalışır, ayırma yapmaz.

inline void setBandPass (Biquad& b, double fc, double q, double sr)   // RBJ band-pass (0 dB tepe)
{
    const double w = juce::MathConstants<double>::twoPi * fc / sr, c = std::cos (w), al = std::sin (w) / (2.0 * q), a0 = 1.0 + al;
    b.b0 = (float) (al / a0); b.b1 = 0.f; b.b2 = (float) (-al / a0); b.a1 = (float) (-2.0 * c / a0); b.a2 = (float) ((1.0 - al) / a0);
}

// WIDER: mid / side genişletme + mono kaynak için ters kutuplu, alçak kesilmiş, hafif modüleli kısa gecikme (Haas) ile ilişkisizleştirme.
// Mono toplamda yan bileşen sıfırlanır (mono uyumlu), bas (~250 Hz altı) ortada kalır.
struct WideChain
{
    static constexpr int kN = 4096, kM = kN - 1;
    float buf[kN] = {};
    int w = 0;
    float lp = 0.f, lfo = 0.f, hpc = 0.02f, dly = 600.f, depth = 20.f, lfoInc = 1e-4f;
    void prepare (double sr)
    {
        hpc = (float) (1.0 - std::exp (-juce::MathConstants<double>::twoPi * 250.0 / sr));
        dly = (float) juce::jmin (0.0135 * sr, (double) kN - 64.0);
        depth = (float) juce::jmin (0.0006 * sr, 40.0);
        lfoInc = (float) (0.35 / sr);
        reset();
    }
    void reset() { std::fill (std::begin (buf), std::end (buf), 0.f); w = 0; lp = lfo = 0.f; }
    // a: 0..1 genişlik. l, r yerinde değişir.
    void process (float& l, float& r, float a)
    {
        const float m = 0.5f * (l + r), s = 0.5f * (l - r);
        lp += hpc * (m - lp);
        buf[w] = m - lp;                                    // alçak kesilmiş orta
        lfo += lfoInc; lfo -= std::floor (lfo);
        const float rp = (float) w - (dly + depth * std::sin (juce::MathConstants<float>::twoPi * lfo));
        const int i0 = (int) std::floor (rp);
        const float fr = rp - (float) i0;
        const float d = buf[i0 & kM] + (buf[(i0 + 1) & kM] - buf[i0 & kM]) * fr;
        w = (w + 1) & kM;
        const float side = s * (1.f + 2.f * a) + 1.1f * a * d;
        const float mk = 1.f / (1.f + 0.3f * a);           // genişledikçe toplam seviye şişmesin
        l = (m + side) * mk; r = (m - side) * mk;
    }
};

// BURN: yüksek sıcaklıklı satürasyon. Sıcaklık = ön kazanç (1..~40x) + parlak ön vurgu; asimetrik (çift harmonik) tanh, ADAA ile aliasing azaltılmış.
// Beast: kazanç x3, ikinci ve daha sert bir kademe, daha açık üst bant. Çıkış seviyesi kazanca göre dengelenir.
struct BurnChain
{
    Biquad pre, hp, lp;
    float x1 = 0.f, f1 = 0.f, x2 = 0.f, f2 = 0.f, dcx = 0.f, dcy = 0.f;
    float heatC = -1.f, drive = 1.f, comp = 1.f;
    bool beastC = false;
    double sr = 44100.0;
    static float lncosh (float x) { x = std::abs (x); return x + std::log1p (std::exp (-2.f * x)) - 0.69314718f; }
    static float adaa (float x, float& xp, float& fp)   // tanh'ın ADAA'sı (birinci derece)
    {
        const float f = lncosh (x), dx = x - xp;
        const float y = std::abs (dx) > 1e-4f ? (f - fp) / dx : std::tanh (0.5f * (x + xp));
        xp = x; fp = f;
        return y;
    }
    void prepare (double s) { sr = s; beastC = false; heatC = -1.f; hp.set (true, 35.0, sr); pre.setPeak (2800.0, 0.7, 5.0, sr); lp.set (false, juce::jmin (9000.0, 0.45 * sr), sr); reset(); }
    void reset() { pre.reset(); hp.reset(); lp.reset(); x1 = f1 = x2 = f2 = dcx = dcy = 0.f; }
    void setup (float heat, bool beast)   // heat 0..1
    {
        if (heat == heatC && beast == beastC) return;
        heatC = heat;
        if (beast != beastC) { beastC = beast; lp.set (false, juce::jmin (beast ? 14000.0 : 9000.0, 0.45 * sr), sr); }
        drive = (1.f + 39.f * std::pow (heat, 1.6f)) * (beast ? 3.f : 1.f);
        comp = (0.17f / std::tanh (0.17f * drive)) * (beast ? 0.9f : 1.f);
    }
    float process (float x)
    {
        float y = pre.process (hp.process (x)) * drive;
        y = adaa (y + 0.12f, x1, f1) - 0.1194f;            // asimetri: çift harmonikler (tanh(0.12) ~ 0.1194)
        if (beastC) y = adaa (y * 2.4f - 0.2f, x2, f2) + 0.1974f;   // 2. kademe: daha sert, ters asimetri (tanh(0.2) ~ 0.1974)
        y = lp.process (y) * comp;
        dcy = y - dcx + 0.9985f * dcy; dcx = y;            // DC bloklama (~10 Hz)
        return dcy;
    }
};

// VOCODER: modülatör = vokal (mono toplam), taşıyıcı = dahili testere / gürültü. Band sayısı 4..32, 100 Hz .. 10 kHz logaritmik.
// Her bantta modülatör zarfı / taşıyıcı zarfı oranıyla taşıyıcı ölçeklenir (seviye taşıyıcıdan bağımsız, vokalin enerjisini korur).
// 4 kHz üstü bantlar ve ŞIPIRTI modu gürültü taşıyıcı kullanır (tıslama / "s" anlaşılır kalır).
// Mod: 0 ROBOT (tek perde), 1 CHORD (3'lü akor), 2 CHOIR (akor, her ses 2 ayrık kopya), 3 WHISPER (sadece gürültü).
// Scale: 0..23 anahtar (C..B maj / min), 24 = AUTO (taşıyıcı vokalin perdesini izler; akor yerine 5'li + oktav).
struct Vocoder
{
    static constexpr int kMax = 32, kVoices = 12;
    Biquad bm[kMax][2], bc[2][kMax][2];
    float envM[kMax] = {}, envC[kMax] = {};
    float ph[2][kVoices] = {}, mul[kVoices] = {}, amp[kVoices] = {};   // mul: kök perdeye oran (ince ayar dahil), kanal başına ayrı ince ayar aşağıda
    float sgn[kVoices] = {};
    int nVoices = 0, nb = 0, keyMode = -1, keyScale = -1;
    float root = 130.8f, rootT = 130.8f;
    double sr = 44100.0;
    float ca = 0.f, cr = 0.f, ck = 0.f, r2m = 0.f, r2o = 0.f, gOut = 2.5f;   // r2m / r2o: giriş / çıkış güç ortalaması, gOut: seviye eşleştirme
    std::uint32_t seed[2] = { 2463534242u, 1812433253u };
    // perde izleyici
    static constexpr int kDec = 4, kBuf = 512, kWin = 256, kHop = 128;
    float dbuf[kBuf] = {}, a1 = 0.f, a2 = 0.f, acc = 0.f;
    int dw = 0, dn = 0, dc = 0, lagMin = 20, lagMax = 150;
    float nccf[kBuf / 2] = {};

    void prepare (double s)
    {
        sr = s;
        ca = (float) (1.0 - std::exp (-1.0 / (0.002 * sr)));    // zarf: 2 ms atak
        cr = (float) (1.0 - std::exp (-1.0 / (0.020 * sr)));    // 20 ms bırakma
        ck = (float) (1.0 - std::exp (-1.0 / (0.08 * sr)));
        const double fd = sr / kDec;
        lagMin = juce::jmax (4, (int) (fd / 500.0)); lagMax = juce::jmin (kBuf / 2 - 2, (int) (fd / 70.0));
        a1 = (float) (1.0 - std::exp (-juce::MathConstants<double>::twoPi * 900.0 / sr));
        nb = 0; keyMode = keyScale = -1;
        reset();
    }
    void reset()
    {
        for (int i = 0; i < kMax; ++i) { bm[i][0].reset(); bm[i][1].reset(); bc[0][i][0].reset(); bc[0][i][1].reset(); bc[1][i][0].reset(); bc[1][i][1].reset(); envM[i] = envC[i] = 0.f; }
        for (int c = 0; c < 2; ++c) for (int v = 0; v < kVoices; ++v) ph[c][v] = (float) ((v * 37 + c * 11) % 97) / 97.f;
        std::fill (std::begin (dbuf), std::end (dbuf), 0.f);
        a2 = acc = 0.f; dw = dn = dc = 0; r2m = r2o = 0.f; gOut = 2.5f;
    }
    void setBands (int n)
    {
        n = juce::jlimit (4, kMax, n);
        if (n == nb) return;
        nb = n;
        const double fmin = 100.0, fmax = juce::jmin (10000.0, 0.45 * sr), r = std::pow (fmax / fmin, 1.0 / n);
        const double q = 0.9 / (std::sqrt (r) - 1.0 / std::sqrt (r));
        for (int i = 0; i < n; ++i)
        {
            const double fc = fmin * std::pow (r, i + 0.5);
            for (int k = 0; k < 2; ++k) { setBandPass (bm[i][k], fc, q, sr); setBandPass (bc[0][i][k], fc, q, sr); setBandPass (bc[1][i][k], fc, q, sr); }
        }
    }
    static float blep (float t, float dt)
    {
        if (t < dt) { t /= dt; return t + t - t * t - 1.f; }
        if (t > 1.f - dt) { t = (t - 1.f) / dt; return t * t + t + t + 1.f; }
        return 0.f;
    }
    float noise (int c) { auto& s = seed[c]; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float) (s & 0xffffff) * (1.f / 8388608.f) - 1.f; }
    void setVoices (int mode, int scale)
    {
        if (mode == keyMode && scale == keyScale) return;
        keyMode = mode; keyScale = scale;
        const bool autoKey = scale >= 24, minor = scale >= 12;
        const int third = autoKey ? 7 : minor ? 3 : 4;
        nVoices = 0;
        auto add = [this] (float semi, float cents, float a, float sg)
        {
            if (nVoices >= kVoices) return;
            mul[nVoices] = std::pow (2.f, semi / 12.f + cents / 1200.f); amp[nVoices] = a; sgn[nVoices] = sg; ++nVoices;   // sg: kanal başına ince ayar yönü (+ sol, - sağ)
        };
        if (mode == 0) { add (0, 7, 1.f, 1.f); add (0, 7, 1.f, -1.f); add (-12, 0, 0.6f, 1.f); }
        else if (mode == 1) { for (int s : { 0, third, 7 }) { add ((float) s, 6, 1.f, 1.f); add ((float) s, 6, 1.f, -1.f); } add (12, 0, 0.5f, 1.f); }
        else if (mode == 2) { for (int s : { 0, third, 7, 12 }) { add ((float) s, 14, 1.f, 1.f); add ((float) s, 14, 1.f, -1.f); add ((float) s, 0, 0.7f, 1.f); } }
    }
    void track (float m)   // vokalin perdesi (AUTO): 4x seyreltilmiş, korelasyon tabanlı
    {
        a2 += a1 * (m - a2);
        acc += a2;
        if (++dc < kDec) return;
        dbuf[dw] = acc * (1.f / kDec); acc = 0.f; dc = 0; dw = (dw + 1) & (kBuf - 1);
        if (++dn < kHop) return;
        dn = 0;
        float e0 = 0.f;
        for (int i = 0; i < kWin; ++i) { const float v = dbuf[(dw - kWin + i) & (kBuf - 1)]; e0 += v * v; }
        if (e0 < 1e-4f * kWin) return;                       // sessiz: son perde tutulur
        float best = 0.f; int bl = 0;
        const int base = dw - kWin - lagMax;
        float e1 = 0.f;
        for (int i = 0; i < kWin; ++i) { const float u = dbuf[(base + i) & (kBuf - 1)]; e1 += u * u; }
        for (int l = lagMin; l <= lagMax; ++l)
        {
            float c = 0.f, e2 = 0.f;
            for (int i = 0; i < kWin; ++i) { const float u = dbuf[(base + i) & (kBuf - 1)], v = dbuf[(base + l + i) & (kBuf - 1)]; c += u * v; e2 += v * v; }
            nccf[l] = c / std::sqrt (juce::jmax (1e-9f, e1 * e2));
            if (nccf[l] > best) { best = nccf[l]; bl = l; }
        }
        if (best < 0.55f) return;                            // perdesiz (tıslama / nefes): son perde tutulur
        for (int l = lagMin + 1; l < lagMax; ++l)            // oktav hatası: ilk yerel tepe >= %85 olanı al
            if (nccf[l] >= 0.85f * best && nccf[l] >= nccf[l - 1] && nccf[l] >= nccf[l + 1]) { bl = l; break; }
        float lag = (float) bl;
        if (bl > lagMin && bl < lagMax)
        {
            const float ya = nccf[bl - 1], yb = nccf[bl], yc = nccf[bl + 1], den = ya - 2.f * yb + yc;
            if (std::abs (den) > 1e-9f) lag += juce::jlimit (-0.5f, 0.5f, 0.5f * (ya - yc) / den);
        }
        rootT = juce::jlimit (70.f, 600.f, (float) (sr / kDec) / lag);
    }
    void process (float inL, float inR, float& oL, float& oR, int mode, int scale, int bands)
    {
        setBands (bands);
        mode = juce::jlimit (0, 3, mode); scale = juce::jlimit (0, 24, scale);
        setVoices (mode, scale);
        const float m = 0.5f * (inL + inR);
        if (scale >= 24) track (m);
        else rootT = 130.8128f * std::pow (2.f, (float) (scale % 12) / 12.f);
        root += (rootT - root) * 0.0015f;                    // perde / anahtar geçişleri yumuşak
        // taşıyıcılar (kanal başına): testere yığını + gürültü
        float saw[2] = { 0.f, 0.f };
        const float norm = nVoices > 0 ? 1.f / std::sqrt ((float) nVoices) : 0.f;
        for (int c = 0; c < 2; ++c)
        {
            float s = 0.f;
            for (int v = 0; v < nVoices; ++v)
            {
                const float f = root * mul[v] * (c == 0 ? (sgn[v] > 0.f ? 1.f : 0.995f) : (sgn[v] > 0.f ? 0.995f : 1.f));   // sol / sağ ince ayar farkı: stereo genişlik
                const float inc = juce::jmin (0.45f, f / (float) sr);
                float& p = ph[c][v];
                s += (2.f * p - 1.f - blep (p, inc)) * amp[v];
                p += inc; if (p >= 1.f) p -= 1.f;
            }
            saw[c] = s * norm;
        }
        const float n0 = noise (0), n1 = noise (1);
        const float nz[2] = { n0, n1 };
        float out[2] = { 0.f, 0.f };
        const int hi = juce::jmax (0, (int) std::floor ((float) nb * std::log (4000.f / 100.f) / std::log ((float) juce::jmin (10000.0, 0.45 * sr) / 100.f)));   // gürültü taşıyıcılı bantların ilk indisi
        for (int i = 0; i < nb; ++i)
        {
            const float y = bm[i][1].process (bm[i][0].process (m)), ay = std::abs (y);
            envM[i] += (ay > envM[i] ? ca : cr) * (ay - envM[i]);
            for (int c = 0; c < 2; ++c)
            {
                const float car = (mode == 3 || i >= hi) ? nz[c] * 0.7f : saw[c];
                const float b = bc[c][i][1].process (bc[c][i][0].process (car)), ab = std::abs (b);
                if (c == 0) envC[i] += (ab > envC[i] ? ca : cr) * (ab - envC[i]);
                out[c] += b * (envM[i] / juce::jmax (1e-4f, envC[i]));
            }
        }
        r2m += ck * (m * m - r2m); r2o += ck * (0.5f * (out[0] * out[0] + out[1] * out[1]) - r2o);
        if (r2o > 1e-9f) gOut += 2.f * ck * (juce::jlimit (0.5f, 8.f, std::sqrt (r2m / r2o)) - gOut);   // çıkış seviyesi vokalinkine eşitlenir
        oL = out[0] * gOut; oR = out[1] * gOut;
    }
};
