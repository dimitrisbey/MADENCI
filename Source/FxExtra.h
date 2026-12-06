#pragma once
// Wider / Burn / Vocoder DSP. PluginProcessor.h, Biquad ve PhoneChain'den sonra include eder.
// Üçü de kanal çifti (L / R) alır, sadece audio thread'de çalışır, ayırma yapmaz.

inline void setBandPass (Biquad& b, double fc, double q, double sr)   // RBJ band-pass (0 dB tepe)
{
    const double w = juce::MathConstants<double>::twoPi * fc / sr, c = std::cos (w), al = std::sin (w) / (2.0 * q), a0 = 1.0 + al;
    b.b0 = (float) (al / a0); b.b1 = 0.f; b.b2 = (float) (-al / a0); b.a1 = (float) (-2.0 * c / a0); b.a2 = (float) ((1.0 - al) / a0);
}

// WIDER: mid / side genişletme. Ortanın (250 Hz üstü) all-pass zinciri ile ilişkisizleştirilmiş kopyası ve hafif modüleli kısa gecikmesi yan kanala eklenir.
// L+R toplamı = 2*mid (yan bileşen toplamda sıfırlanır): mono uyumlu. Yan kanalın 150 Hz altı dokunulmaz, bas ortada kalır.
// All-pass genlik tepkisini bozmadığı için stereoda tarak filtresi rengi oluşmaz; gecikme yolu sadece hafif karıştırılır.
struct WideChain
{
    static constexpr int kN = 2048, kM = kN - 1, kAP = 4;
    float buf[kN] = {}, ap[kAP][kN] = {};
    int w = 0;
    float hpl = 0.f, sl = 0.f, lfo = 0.f, hpc = 0.02f, sc = 0.02f, dly = 500.f, depth = 20.f, lfoInc = 1e-4f;
    int apD[kAP] = { 80, 140, 205, 290 };
    float apG[kAP] = { 0.62f, -0.58f, 0.54f, -0.5f };
    void prepare (double sr)
    {
        hpc = (float) (1.0 - std::exp (-juce::MathConstants<double>::twoPi * 250.0 / sr));
        sc = (float) (1.0 - std::exp (-juce::MathConstants<double>::twoPi * 150.0 / sr));
        dly = (float) juce::jmin (0.011 * sr, (double) kN - 64.0);
        depth = (float) juce::jmin (0.0005 * sr, 40.0);
        lfoInc = (float) (0.3 / sr);
        const double ms[kAP] = { 1.7, 2.9, 4.3, 6.1 };
        for (int i = 0; i < kAP; ++i) apD[i] = juce::jlimit (8, kN - 8, (int) std::lround (ms[i] * 0.001 * sr));
        reset();
    }
    void reset() { std::fill (std::begin (buf), std::end (buf), 0.f); for (auto& a : ap) std::fill (std::begin (a), std::end (a), 0.f); w = 0; hpl = sl = lfo = 0.f; }
    // a: 0..1 genişlik. l, r yerinde değişir.
    void process (float& l, float& r, float a)
    {
        const float m = 0.5f * (l + r), s = 0.5f * (l - r);
        hpl += hpc * (m - hpl);
        const float mh = m - hpl;                             // 250 Hz üstü orta
        float d = mh;
        for (int i = 0; i < kAP; ++i)                         // all-pass zinciri: aynı genlik, farklı faz
        {
            const float z = ap[i][(w - apD[i]) & kM], v = d - apG[i] * z;
            ap[i][w & kM] = v; d = z + apG[i] * v;
        }
        buf[w] = mh;
        lfo += lfoInc; lfo -= std::floor (lfo);
        const float rp = (float) w - (dly + depth * std::sin (juce::MathConstants<float>::twoPi * lfo));
        const int i0 = (int) std::floor (rp);
        const float fr = rp - (float) i0;
        const float h = buf[i0 & kM] + (buf[(i0 + 1) & kM] - buf[i0 & kM]) * fr;
        w = (w + 1) & kM;
        sl += sc * (s - sl);                                  // yan kanalın bası (korunur)
        const float sh = s - sl, a2 = a * a;
        const float side = sl + sh * (1.f + 1.6f * a) + a * (0.92f * d + 0.5f * a2 * h);
        const float mk = 1.f / (1.f + 0.32f * a);            // genişledikçe toplam seviye şişmesin
        l = (m + side) * mk; r = (m - side) * mk;
    }
};

// BURN: yüksek sıcaklıklı satürasyon. Sıcaklık = ön kazanç (1..~50x) + sıcaklıkla artan parlak ön vurgu + sıkılaşan bas (çamurlaşma yok).
// İki kademe de asimetrik (çift harmonik) tanh, ADAA ile aliasing azaltılmış. Oversampling yok: sıfır gecikme. Sıcaklık 0 = neredeyse şeffaf (alçak geçiren ~18 kHz).
// Beast: kazanç x2.5, ikinci ve daha sert bir kademe, daha açık üst bant. Çıkış seviyesi, referans seviyede (-18 dBFS RMS) giriş = çıkış olacak şekilde eşitlenir.
struct BurnChain
{
    Biquad pre, hp, lp, lp2;
    float x1 = 0.f, f1 = 0.f, x2 = 0.f, f2 = 0.f, dcx = 0.f, dcy = 0.f, dcR = 0.9985f;
    float heatC = -1.f, drive = 1.f, comp = 1.f, b1 = 0.12f, b2 = 0.2f, g2 = 2.4f, tb1 = 0.1194f, tb2 = 0.1974f;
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
    void prepare (double s)
    {
        sr = s; beastC = false; heatC = -1.f; dcR = (float) std::exp (-juce::MathConstants<double>::twoPi * 10.0 / sr); setup (0.5f, false); reset();
    }
    void reset() { pre.reset(); hp.reset(); lp.reset(); lp2.reset(); x1 = f1 = x2 = f2 = dcx = dcy = 0.f; }
    float shape (float u) const   // statik eğri (ADAA'sız), seviye eşitleme için
    {
        float y = std::tanh (u * drive + b1) - tb1;
        if (beastC) y = std::tanh (y * g2 - b2) + tb2;
        return y;
    }
    void setup (float heat, bool beast)   // heat 0..1
    {
        if (heat == heatC && beast == beastC) return;
        heatC = heat; beastC = beast;
        const float h = juce::jlimit (0.f, 1.f, heat);
        drive = (1.f + 49.f * std::pow (h, 1.5f)) * (beast ? 2.5f : 1.f);
        b1 = 0.06f + 0.16f * h; b2 = 0.12f + 0.16f * h; g2 = beast ? 2.4f + 1.2f * h : 1.f;
        tb1 = std::tanh (b1); tb2 = std::tanh (b2);
        hp.set (true, 30.0 + (beast ? 150.0 : 110.0) * h * h, sr);                       // sıcaklıkla bas sıkılaşır
        pre.setPeak (2600.0, 0.8, (beast ? 8.0 : 6.0) * h, sr);                           // parlak ön vurgu
        const double lpF = juce::jmin (0.45 * sr, (beast ? 17000.0 : 18000.0 - 9500.0 * h) );   // burn: 18k -> 8.5k, beast: açık
        lp.set (false, lpF, sr); lp2.set (false, lpF, sr);
        // seviye eşitleme: referans sinüs (0.18 tepe, ~ -18 dBFS RMS) statik eğriden geçirilir, RMS oranı kazanç olur
        const float ref = 0.18f; double ei = 0.0, eo = 0.0;
        for (int i = 0; i < 32; ++i) { const float u = ref * std::sin (juce::MathConstants<float>::twoPi * ((float) i + 0.5f) / 32.f), y = shape (u); ei += (double) u * u; eo += (double) y * y; }
        comp = eo > 1e-9 ? (float) std::sqrt (ei / eo) * (float) std::pow (10.0, -0.5 * (beast ? 8.0 : 6.0) * h / 20.0) : 1.f;   // ön vurgunun seviye payı düşülür
    }
    float process (float x)
    {
        float y = pre.process (hp.process (x)) * drive;
        y = adaa (y + b1, x1, f1) - tb1;                    // asimetri: çift harmonikler
        if (beastC) y = adaa (y * g2 - b2, x2, f2) + tb2;   // 2. kademe: daha sert, ters asimetri
        y = lp2.process (lp.process (y)) * comp;            // 4. derece: üst bandı kes
        dcy = y - dcx + dcR * dcy; dcx = y;                 // DC bloklama (~10 Hz)
        return dcy;
    }
};

// VOCODER: modülatör = vokal (mono toplam), taşıyıcı = dahili testere / gürültü. Band sayısı 4..32, 90 Hz .. 12 kHz logaritmik.
// Her bantta modülatör zarfı / taşıyıcı zarfı oranıyla taşıyıcı ölçeklenir (seviye taşıyıcıdan bağımsız). Zarf atak / bırakma banda göre ayarlı (bas yavaş, tiz hızlı).
// Tıslama algılayıcı: "s / t / ş / f" anında 1.5 kHz üstü bantların taşıyıcısı gürültüye geçer, 5 kHz üstü her zaman ağırlıklı gürültü.
// Mod: 0 ROBOT (tek perde), 1 CHORD (3'lü akor), 2 CHOIR (akor, her ses 2 ayrık kopya + yavaş sapma), 3 WHISPER (sadece gürültü).
// Scale: 0..23 anahtar (C..B maj / min), 24 = AUTO (taşıyıcı vokalin perdesini izler; akor yerine 5'li + oktav).
struct Vocoder
{
    static constexpr int kMax = 32, kVoices = 12;
    Biquad bm[kMax][2], bc[2][kMax][2];
    float envM[kMax] = {}, envC[2][kMax] = {}, caB[kMax] = {}, crB[kMax] = {};
    float ph[2][kVoices] = {}, mul[kVoices] = {}, amp[kVoices] = {}, sgn[kVoices] = {}, drift[kVoices] = {}, vph[kVoices] = {}, vmod[kVoices] = {};
    int nVoices = 0, nb = 0, keyMode = -1, keyScale = -1, ctl = 0, loB = 0, hiB = 0;
    float root = 130.8f, rootT = 130.8f, driftAmt = 0.f;
    double sr = 44100.0;
    float ck = 0.f, r2m = 0.f, r2o = 0.f, gOut = 2.5f, lpHF = 0.f, hfE = 0.f, lfE = 0.f, uv = 0.f, uvA = 0.f, uvK = 0.f, a3k = 0.f, vInc = 0.f;
    std::uint32_t seed[2] = { 2463534242u, 1812433253u };
    // perde izleyici
    static constexpr int kDec = 4, kBuf = 512, kWin = 256, kHop = 128;
    float dbuf[kBuf] = {}, a1 = 0.f, a2 = 0.f, acc = 0.f;
    int dw = 0, dn = 0, dc = 0, lagMin = 20, lagMax = 150;
    float nccf[kBuf / 2] = {};

    void prepare (double s)
    {
        sr = s;
        ck = (float) (1.0 - std::exp (-1.0 / (0.08 * sr)));
        uvA = (float) (1.0 - std::exp (-1.0 / (0.004 * sr)));     // tıslama algılayıcı: hızlı yükselir
        uvK = (float) (1.0 - std::exp (-1.0 / (0.030 * sr)));     // ve yavaş söner
        a3k = (float) (1.0 - std::exp (-juce::MathConstants<double>::twoPi * 3000.0 / sr));
        vInc = (float) (juce::MathConstants<double>::twoPi * 5.3 / sr);
        const double fd = sr / kDec;
        lagMin = juce::jmax (4, (int) (fd / 500.0)); lagMax = juce::jmin (kBuf / 2 - 2, (int) (fd / 70.0));
        a1 = (float) (1.0 - std::exp (-juce::MathConstants<double>::twoPi * 900.0 / sr));
        nb = 0; keyMode = keyScale = -1;
        reset();
    }
    void reset()
    {
        for (int i = 0; i < kMax; ++i) { bm[i][0].reset(); bm[i][1].reset(); for (int c = 0; c < 2; ++c) { bc[c][i][0].reset(); bc[c][i][1].reset(); envC[c][i] = 0.f; } envM[i] = 0.f; }
        for (int c = 0; c < 2; ++c) for (int v = 0; v < kVoices; ++v) ph[c][v] = (float) ((v * 37 + c * 11) % 97) / 97.f;
        for (int v = 0; v < kVoices; ++v) { vph[v] = (float) v * 1.9f; vmod[v] = 1.f; }
        std::fill (std::begin (dbuf), std::end (dbuf), 0.f);
        a2 = acc = lpHF = hfE = lfE = uv = 0.f; dw = dn = dc = ctl = 0; r2m = r2o = 0.f; gOut = 2.5f;
    }
    void setBands (int n)
    {
        n = juce::jlimit (4, kMax, n);
        if (n == nb) return;
        nb = n;
        const double fmin = 90.0, fmax = juce::jmin (12000.0, 0.45 * sr), r = std::pow (fmax / fmin, 1.0 / n);
        const double q = 0.95 / (std::sqrt (r) - 1.0 / std::sqrt (r));
        loB = hiB = n;
        for (int i = 0; i < n; ++i)
        {
            const double fc = fmin * std::pow (r, i + 0.5);
            for (int k = 0; k < 2; ++k) { setBandPass (bm[i][k], fc, q, sr); setBandPass (bc[0][i][k], fc, q, sr); setBandPass (bc[1][i][k], fc, q, sr); }
            const double per = 1.0 / fc, att = juce::jlimit (0.0008, 0.006, 0.6 * per), rel = juce::jlimit (0.008, 0.030, 3.0 * per + 0.006);   // atak: periyodun 0.6'sı, bırakma: bas yavaş, tiz hızlı
            caB[i] = (float) (1.0 - std::exp (-1.0 / (att * sr))); crB[i] = (float) (1.0 - std::exp (-1.0 / (rel * sr)));
            if (fc >= 1500.0 && loB == n) loB = i;
            if (fc >= 5000.0 && hiB == n) hiB = i;
        }
        for (int i = 0; i < kMax; ++i) { envM[i] = 0.f; envC[0][i] = envC[1][i] = 0.f; }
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
        driftAmt = mode == 2 ? 9.f : mode == 1 ? 4.f : 2.f;   // sent cinsinden yavaş perde sapması: koro canlı, robot neredeyse sabit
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
        // tıslama algılayıcı: 3 kHz üstü / altı enerji oranı
        lpHF += a3k * (m - lpHF);
        const float hAbs = std::abs (m - lpHF), lAbs = std::abs (lpHF);
        hfE += (hAbs > hfE ? uvA : uvK) * (hAbs - hfE); lfE += (lAbs > lfE ? uvA : uvK) * (lAbs - lfE);
        const float ratio = hfE / (hfE + lfE + 1e-5f), tgt = juce::jlimit (0.f, 1.f, (ratio - 0.5f) * 5.f) * (hfE > 1e-3f ? 1.f : hfE * 1000.f);
        uv += (tgt > uv ? uvA : uvK) * (tgt - uv);
                const float me = m;
        // vibrato / sapma: kontrol hızında (32 örnekte bir)
        if ((ctl++ & 31) == 0)
            for (int v = 0; v < nVoices; ++v) { vph[v] += vInc * 32.f * (1.f + 0.13f * (float) v); if (vph[v] > 6.2831853f) vph[v] -= 6.2831853f; vmod[v] = std::pow (2.f, driftAmt * std::sin (vph[v]) / 1200.f); }
        // taşıyıcılar (kanal başına): testere yığını + gürültü
        float saw[2] = { 0.f, 0.f };
        const float norm = nVoices > 0 ? 1.f / std::sqrt ((float) nVoices) : 0.f;
        for (int c = 0; c < 2; ++c)
        {
            float s = 0.f;
            for (int v = 0; v < nVoices; ++v)
            {
                const float f = root * mul[v] * vmod[v] * (c == 0 ? (sgn[v] > 0.f ? 1.f : 0.995f) : (sgn[v] > 0.f ? 0.995f : 1.f));   // sol / sağ ince ayar farkı: stereo genişlik
                const float inc = juce::jmin (0.45f, f / (float) sr);
                float& p = ph[c][v];
                s += (2.f * p - 1.f - blep (p, inc)) * amp[v];
                p += inc; if (p >= 1.f) p -= 1.f;
            }
            saw[c] = s * norm;
        }
        const float nz[2] = { noise (0), noise (1) };
        const float wMid = mode == 3 ? 1.f : uv * 0.75f, wHi = mode == 3 ? 1.f : 0.7f + 0.3f * uv;   // gürültü payı: orta bantlar tıslamada, tiz bantlar hep
        float out[2] = { 0.f, 0.f };
        for (int i = 0; i < nb; ++i)
        {
            const float y = bm[i][1].process (bm[i][0].process (me)), ay = std::abs (y);
            envM[i] += (ay > envM[i] ? caB[i] : crB[i]) * (ay - envM[i]);
            const float em = envM[i];
            for (int c = 0; c < 2; ++c)
            {
                const float wn = mode == 3 || i >= hiB ? wHi : i >= loB ? wMid : 0.f;
                const float car = saw[c] * (1.f - wn) + nz[c] * 0.7f * wn;
                const float b = bc[c][i][1].process (bc[c][i][0].process (car)), ab = std::abs (b);
                float& ec = envC[c][i];
                ec += (ab > ec ? caB[i] : crB[i]) * (ab - ec);
                out[c] += b * (em / juce::jmax (1e-4f, ec));
            }
        }
        r2m += ck * (m * m - r2m); r2o += ck * (0.5f * (out[0] * out[0] + out[1] * out[1]) - r2o);
        if (r2o > 1e-9f) gOut += 2.f * ck * (juce::jlimit (0.5f, 8.f, std::sqrt (r2m / r2o)) - gOut);   // çıkış seviyesi vokalinkine eşitlenir
        oL = 1.2f * std::tanh (out[0] * gOut * (1.f / 1.2f)); oR = 1.2f * std::tanh (out[1] * gOut * (1.f / 1.2f));   // yumuşak sınırlayıcı: tepe kırpılmaz
    }
};
