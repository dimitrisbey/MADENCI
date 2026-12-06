#pragma once
#include "PluginProcessor.h"

// Gang Vocal: kaynak bölgenin (mono) birçok kopyası, worker thread'inde ÖNCEDEN render edilir (reverse reverb / stutter gibi).
// Her kopya: kendi karakteri (erkek / kadın / çocuk / uzak / yakın / yerden / boğuk / bağıran), kendi perdesi (SCALE'den çıkmaz), gecikmesi, panı, mesafesi.
namespace gang
{
    // f0[i]: Hz (0 = perdesiz). Kare merkezi = off + i * hop (örnek)
    struct Track { std::vector<float> f0; int hop = 1, off = 0; };

    // YIN: ~12 kHz'e indirilmiş sinyalde, 30 ms pencere, 10 ms adım
    inline Track trackPitch (const std::vector<float>& x, double sr)
    {
        Track t;
        const int dec = juce::jmax (1, (int) std::lround (sr / 12000.0)), nd = (int) x.size() / dec;
        std::vector<float> d ((size_t) nd);
        for (int i = 0; i < nd; ++i) { float s = 0.f; for (int j = 0; j < dec; ++j) s += x[(size_t) (i * dec + j)]; d[(size_t) i] = s / (float) dec; }
        const double sd = sr / dec;
        const int W = (int) (sd * 0.030), tauMin = juce::jmax (2, (int) (sd / 800.0)), tauMax = (int) (sd / 70.0), hopD = juce::jmax (1, (int) (sd * 0.010));
        t.hop = hopD * dec; t.off = (W / 2) * dec;
        std::vector<float> cm ((size_t) tauMax + 2);
        for (int c = 0; c + W + tauMax < nd; c += hopD)
        {
            float en = 0.f;
            for (int j = 0; j < W; ++j) en += d[(size_t) (c + j)] * d[(size_t) (c + j)];
            if (en / (float) W < 1e-6f) { t.f0.push_back (0.f); continue; }   // ~ -60 dBFS RMS altı
            float run = 0.f;
            cm[0] = 1.f;
            for (int tau = 1; tau <= tauMax; ++tau)
            {
                float sum = 0.f;
                for (int j = 0; j < W; ++j) { const float df = d[(size_t) (c + j)] - d[(size_t) (c + j + tau)]; sum += df * df; }
                run += sum;
                cm[(size_t) tau] = run > 1e-12f ? sum * (float) tau / run : 1.f;
            }
            int best = -1;
            for (int tau = tauMin; tau < tauMax; ++tau)
                if (cm[(size_t) tau] < 0.15f) { while (tau + 1 < tauMax && cm[(size_t) tau + 1] < cm[(size_t) tau]) ++tau; best = tau; break; }
            if (best < 0) { t.f0.push_back (0.f); continue; }
            float r = (float) best;
            const float a = cm[(size_t) best - 1], b = cm[(size_t) best], c2 = cm[(size_t) best + 1], den = a - 2.f * b + c2;
            if (den != 0.f) r += 0.5f * (a - c2) / den;
            t.f0.push_back ((float) sd / r);
        }
        return t;
    }

    inline float medianF0 (const Track& t)
    {
        std::vector<float> v;
        for (float f : t.f0) if (f > 0.f) v.push_back (f);
        if (v.empty()) return 0.f;
        std::nth_element (v.begin(), v.begin() + (long) v.size() / 2, v.end());
        return v[v.size() / 2];
    }

    // Krumhansl-Schmuckler: perde sınıfı histogramı -> en iyi majör (0..11) / minör (12..23)
    inline int detectScale (const Track& t)
    {
        static const float prof[2][12] = { { 6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f },
                                           { 6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f } };
        float h[12] = {}, tot = 0.f;
        for (float f : t.f0)
            if (f > 0.f) { h[(((int) std::lround (69.f + 12.f * std::log2 (f / 440.f))) % 12 + 12) % 12] += 1.f; tot += 1.f; }
        if (tot < 5.f) return 0;
        float best = -2.f; int bi = 0;
        for (int m = 0; m < 2; ++m)
            for (int k = 0; k < 12; ++k)
            {
                float mh = 0.f, mp = 0.f;
                for (int i = 0; i < 12; ++i) { mh += h[(i + k) % 12]; mp += prof[m][i]; }
                mh /= 12.f; mp /= 12.f;
                float sxy = 0.f, sxx = 0.f, syy = 0.f;
                for (int i = 0; i < 12; ++i)
                {
                    const float x = h[(i + k) % 12] - mh, y = prof[m][i] - mp;
                    sxy += x * y; sxx += x * x; syy += y * y;
                }
                const float r = sxy / std::sqrt (juce::jmax (1e-9f, sxx * syy));
                if (r > best) { best = r; bi = m * 12 + k; }
            }
        return bi;
    }

    // m (MIDI, kesirli) en yakın gam sesine oturur, sonra shiftDeg DERECE kaydırılır: sonuç her zaman gamın içinde
    inline float snapScale (float m, int key, bool minor, int shiftDeg)
    {
        static const int maj[7] = { 0, 2, 4, 5, 7, 9, 11 }, mnr[7] = { 0, 2, 3, 5, 7, 8, 10 };
        const int* S = minor ? mnr : maj;
        const float rel = m - (float) key;
        const int oct = (int) std::floor (rel / 12.f);
        const float r = rel - 12.f * (float) oct;
        int bd = 0; float bdist = 1e9f;
        for (int d = 0; d <= 7; ++d)
        {
            const float dist = std::abs (r - (d == 7 ? 12.f : (float) S[d]));
            if (dist < bdist) { bdist = dist; bd = d; }
        }
        const int deg = oct * 7 + bd + shiftDeg, o2 = (int) std::floor ((float) deg / 7.f), d2 = deg - 7 * o2;
        return (float) key + 12.f * (float) o2 + (float) S[d2];
    }

    inline float hash01 (std::uint32_t a, std::uint32_t b)
    {
        std::uint32_t x = a * 747796405u + b * 2891336453u + 12345u;
        x = ((x >> ((x >> 28u) + 4u)) ^ x) * 277803737u;
        x = (x >> 22u) ^ x;
        return (float) (x & 0xffffffu) / 16777216.f;
    }

    // Tek kanallı, iki tap'li pitch shifter (PitchShifter ile aynı, cos tek sefer)
    struct Shifter
    {
        std::vector<float> buf = std::vector<float> (16384, 0.f);
        int w = 0;
        float phase = 0.f;
        float process (float x, float ratio, float win)
        {
            const int m = (int) buf.size() - 1;
            buf[(size_t) w] = x;
            phase += (1.f - ratio) / win;
            phase -= std::floor (phase);
            const float c = std::cos (juce::MathConstants<float>::twoPi * phase);
            float y = 0.f;
            for (int k = 0; k < 2; ++k)
            {
                float ph = phase + 0.5f * (float) k;
                if (ph >= 1.f) ph -= 1.f;
                const float rp = (float) w - ph * win;
                const int i0 = (int) std::floor (rp);
                const float fr = rp - (float) i0, g = k == 0 ? 0.5f - 0.5f * c : 0.5f + 0.5f * c;
                const float a = buf[(size_t) (i0 & m)], b = buf[(size_t) ((i0 + 1) & m)];
                y += (a + (b - a) * fr) * g;
            }
            w = (w + 1) & m;
            return y;
        }
    };

    // Ses karakterleri. hz: hedef perde ortası (0 = kaynakla aynı oktav), lp / hp: Hz (0 = yok), lowDb / highDb: 140 Hz / 5 kHz tepe, dist: mesafe (0 yakın, 1 uzak), level: göreli seviye
    struct Char { float hz, lp, hp, lowDb, highDb, dist, level; };
    inline const Char& charOf (int i)
    {
        static const Char c[8] = {
            {   0.f,     0.f,    0.f,  0.f,  1.5f, 0.00f, 1.00f },   // 0 yakın
            { 120.f,     0.f,    0.f,  2.5f, 0.f,  0.15f, 0.95f },   // 1 erkek
            { 240.f,     0.f,    0.f,  0.f,  2.5f, 0.15f, 0.95f },   // 2 kadın
            { 480.f,     0.f,  250.f, -3.f,  4.f,  0.20f, 0.85f },   // 3 çocuk
            {   0.f,  3800.f,  200.f,  0.f, -2.f,  1.00f, 0.70f },   // 4 uzaktan
            {  90.f,  1100.f,    0.f,  6.f, -6.f,  0.60f, 0.80f },   // 5 yerden
            {   0.f,  1500.f,    0.f,  3.f, -6.f,  0.50f, 0.85f },   // 6 boğuk
            {   0.f,     0.f,    0.f,  0.f,  2.f,  0.30f, 1.00f }    // 7 bağıran
        };
        return c[i & 7];
    }

    // src: mono bölge. Çıkış N = src + tailN örnek, stereo. mode 0 OMG, 1 HARMONY. scaleIdx 0..23, 24 = otomatik. depth / rnd 0..1.
    inline void render (const std::vector<float>& srcIn, double sr, int voices, int mode, int scaleIdx, float depth, float rnd, int tailN,
                        std::vector<float>& oL, std::vector<float>& oR)
    {
        const int n = (int) srcIn.size(), N = n + tailN, pad = (int) (0.012 * sr) + 8;
        voices = juce::jlimit (2, 32, voices); depth = juce::jlimit (0.f, 1.f, depth); rnd = juce::jlimit (0.f, 1.f, rnd);
        oL.assign ((size_t) (N + pad), 0.f); oR = oL;
        std::vector<float> bus ((size_t) N, 0.f), src = srcIn;
        const int fe = juce::jmin (n / 2, (int) (0.003 * sr));
        for (int i = 0; i < fe; ++i) { const float g = (float) i / (float) fe; src[(size_t) i] *= g; src[(size_t) (n - 1 - i)] *= g; }

        const auto tr = trackPitch (src, sr);
        const float med = medianF0 (tr);
        if (scaleIdx < 0 || scaleIdx > 23) scaleIdx = detectScale (tr);
        const int key = scaleIdx % 12; const bool minor = scaleIdx >= 12;

        static const int order[8] = { 0, 2, 1, 7, 3, 4, 6, 5 }, harm[8] = { 0, 2, 4, 0, -3, 5, -2, 4 };   // karakter sırası / HARMONY derece kaydırması (3. = 2, 5. = 4, 6. = 5 ...)
        const float win = (float) (0.05 * sr), smA = 1.f - std::exp (-1.f / (float) (0.02 * sr));
        std::vector<float> rf (tr.f0.size());

        for (int v = 0; v < voices; ++v)
        {
            const auto& ch = charOf (order[v & 7]);
            const auto u = (std::uint32_t) v;
            const float r1 = hash01 (u, 1), r2 = hash01 (u, 2), r3 = hash01 (u, 3), r4 = hash01 (u, 4);

            // perde planı: oktav (karaktere göre) + HARMONY'de derece kayması; her kare gama oturur
            int oct = 0;
            if (ch.hz > 0.f && med > 0.f) oct = juce::jlimit (-2, 2, juce::roundToInt (std::log2 (ch.hz / med)));
            const int shiftDeg = 7 * oct + (mode == 1 ? harm[v & 7] : 0);
            const float detune = (r2 * 2.f - 1.f) * (6.f + 20.f * rnd) / 1200.f;   // en az ±6 cent: tam unison tarak süzgeci yapmasın
            float hold = std::pow (2.f, (float) oct + detune);
            int first = -1;
            for (size_t f = 0; f < tr.f0.size(); ++f)
            {
                if (tr.f0[f] > 0.f)
                {
                    const float m = 69.f + 12.f * std::log2 (tr.f0[f] / 440.f);
                    hold = std::pow (2.f, (snapScale (m, key, minor, shiftDeg) - m) / 12.f + detune);
                    if (first < 0) first = (int) f;
                }
                rf[f] = hold = juce::jlimit (0.25f, 4.f, hold);
            }
            for (int f = 0; f < first; ++f) rf[(size_t) f] = rf[(size_t) first];

            // mesafe / konum / seviye
            const float dist = juce::jlimit (0.f, 1.f, ch.dist * (0.7f + 0.6f * r3)), gpos = std::fmod (0.31f + (float) v * 0.618034f, 1.f) * 2.f - 1.f;
            const float pan = juce::jlimit (-1.f, 1.f, (0.06f + 0.94f * depth) * gpos), th = (pan + 1.f) * juce::MathConstants<float>::pi * 0.25f;
            const float gl = juce::MathConstants<float>::sqrt2 * std::cos (th), gr = juce::MathConstants<float>::sqrt2 * std::sin (th);
            const float haas = depth * 0.008f * gpos;   // geniş: uzak kulak 0..8 ms gecikir (yakın kulak gecikmez)
            const int dl = haas > 0.f ? juce::roundToInt (haas * (float) sr) : 0, dr = haas < 0.f ? juce::roundToInt (-haas * (float) sr) : 0;
            const float lv = ch.level * std::pow (10.f, (r4 * 2.f - 1.f) * rnd * 3.f / 20.f) * (1.f - 0.35f * depth * dist);
            const float send = depth * (0.08f + 0.92f * dist);
            const double dly = (double) rnd * r1 * 0.09 * sr;                  // Randomness 0 = hiç gecikme yok
            const double lfoAmp = (double) rnd * 0.0015 * sr, lfoW = juce::MathConstants<double>::twoPi * (0.3 + 0.9 * (double) hash01 (u, 5)) / sr;
            double ls = std::sin (6.2831853 * (double) hash01 (u, 6)), lc = std::cos (6.2831853 * (double) hash01 (u, 6));
            const double rs = std::sin (lfoW), rc = std::cos (lfoW);
            const double comp = 0.5 * (double) win;

            Biquad hp, lp1, lp2, far, lo, hi;
            if (ch.hp > 0.f) hp.set (true, ch.hp, sr);
            if (ch.lp > 0.f) { lp1.set (false, ch.lp, sr); lp2.set (false, ch.lp, sr); }
            const double fc = juce::jmin (0.45 * sr, 18000.0 * std::pow (0.14, (double) (depth * dist)));
            if (depth * dist > 0.02f) far.set (false, fc, sr);
            if (std::abs (ch.lowDb) > 0.1f) lo.setPeak (140.0, 0.7, ch.lowDb, sr);
            if (std::abs (ch.highDb) > 0.1f) hi.setPeak (5000.0, 0.7, ch.highDb, sr);
            auto sh = std::make_unique<Shifter>();
            float sm = rf.empty() ? hold : rf[0];

            for (int i = 0; i < N; ++i)
            {
                const double t = (double) i - dly + comp - lfoAmp * ls;   // comp: pitch shifter ortalama gecikmesi (win / 2) önceden alınır, sesler lead vokalle hizalı kalır
                { const double nls = ls * rc + lc * rs; lc = lc * rc - ls * rs; ls = nls; }
                const double td = (double) i - dly;
                float x = 0.f;
                const auto i0 = (juce::int64) std::floor (t);
                if (i0 >= -1 && i0 < n)
                {
                    const float fr = (float) (t - (double) i0), a = i0 >= 0 ? src[(size_t) i0] : 0.f, b = i0 + 1 < n ? src[(size_t) (i0 + 1)] : 0.f;
                    x = a + (b - a) * fr;
                }
                float rr = sm;
                if (! rf.empty())
                {
                    const float pos = juce::jlimit (0.f, (float) rf.size() - 1.f, (float) ((td - (double) tr.off) / (double) tr.hop));
                    const int k0 = (int) pos;
                    const float fr = pos - (float) k0;
                    rr = rf[(size_t) k0] + (rf[(size_t) juce::jmin ((int) rf.size() - 1, k0 + 1)] - rf[(size_t) k0]) * fr;
                }
                sm += smA * (rr - sm);
                float y = sh->process (x, sm, win);
                y = hi.process (lo.process (far.process (lp2.process (lp1.process (hp.process (y))))));
                if (mode == 0) y = std::tanh (1.5f * y) * 0.75f;   // OMG: bağıran, hafif doygun
                y *= lv;
                oL[(size_t) (i + dl)] += y * gl;
                oR[(size_t) (i + dr)] += y * gr;
                bus[(size_t) i] += y * send;
            }
        }

        // uzaktaki seslerin ortak reverb'ü (Depth ile gönderilir)
        {
            std::vector<float> rl = bus, rr = bus;
            juce::Reverb rv;
            rv.setSampleRate (sr);
            juce::Reverb::Parameters p;
            p.roomSize = 0.75f; p.damping = 0.45f; p.wetLevel = 0.33f; p.dryLevel = 0.f; p.width = 1.f; p.freezeMode = 0.f;
            rv.setParameters (p);
            rv.processStereo (rl.data(), rr.data(), N);
            for (int i = 0; i < N; ++i) { oL[(size_t) i] += rl[(size_t) i]; oR[(size_t) i] += rr[(size_t) i]; }
        }
        oL.resize ((size_t) N); oR.resize ((size_t) N);

        // seviye: toplam, kaynağın RMS'ine eşitlenir (ses sayısı / eş fazlılık seviyeyi değiştirmesin)
        double se = 0.0, oe = 0.0;
        for (int i = 0; i < n; ++i) { se += (double) src[(size_t) i] * src[(size_t) i]; oe += 0.5 * ((double) oL[(size_t) i] * oL[(size_t) i] + (double) oR[(size_t) i] * oR[(size_t) i]); }
        const float g = oe > 1e-12 && se > 1e-12 ? juce::jlimit (0.05f, 12.f, (float) std::sqrt (se / oe) * 1.1f) : 1.f;
        const int fi = juce::jmin (N / 4, (int) (0.002 * sr)), fo = juce::jmin (N / 4, (int) (0.1 * sr));
        for (int i = 0; i < N; ++i)
        {
            float k = g;
            if (i < fi) k *= (float) i / (float) fi;
            if (N - 1 - i < fo) { const float c = std::cos (juce::MathConstants<float>::halfPi * (1.f - (float) (N - 1 - i) / (float) fo)); k *= c * c; }
            oL[(size_t) i] *= k; oR[(size_t) i] *= k;
        }
    }
}
