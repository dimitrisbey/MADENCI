#pragma once
#include "PluginProcessor.h"

// Gang Vocal: kaynak bölgenin (mono) birçok kopyası, worker thread'inde ÖNCEDEN render edilir (reverse reverb / stutter gibi).
// Her kopya: kendi karakteri (erkek / kadın / çocuk / uzak / yakın / yerden / boğuk / bağıran), kendi perdesi (SCALE'den çıkmaz), gecikmesi, panı, mesafesi.
namespace gang
{
    // f0[i]: Hz (0 = perdesiz). Kare merkezi = off + i * hop (örnek)
    struct Track { std::vector<float> f0; int hop = 1, off = 0; };

    // YIN hatalarını ayıklar: yerel medyandan 3 yarım ses fazla sapan kare (oktav hatası) medyana çekilir, 3 kareden kısa perdeli parçalar atılır
    inline void cleanTrack (Track& t)
    {
        const int F = (int) t.f0.size();
        auto o = t.f0;
        for (int f = 0; f < F; ++f)
        {
            if (t.f0[(size_t) f] <= 0.f) continue;
            float v[7]; int c = 0;
            for (int k = juce::jmax (0, f - 3); k <= juce::jmin (F - 1, f + 3); ++k) if (t.f0[(size_t) k] > 0.f) v[c++] = t.f0[(size_t) k];
            std::sort (v, v + c);
            const float md = v[c / 2];
            if (std::abs (std::log2 (t.f0[(size_t) f] / md)) > 0.25f) o[(size_t) f] = md;
        }
        t.f0 = o;
        for (int f = 0; f < F;)
        {
            if (t.f0[(size_t) f] <= 0.f) { ++f; continue; }
            int e = f; while (e < F && t.f0[(size_t) e] > 0.f) ++e;
            if (e - f < 3) for (int k = f; k < e; ++k) t.f0[(size_t) k] = 0.f;
            f = e;
        }
    }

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
        cleanTrack (t);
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

    // 4 noktalı kübik (Hermite) okuma, dışarısı 0
    inline float hermite (const float* x, int n, double t)
    {
        const int i = (int) std::floor (t);
        const float f = (float) (t - (double) i);
        auto g = [&] (int k) { return k >= 0 && k < n ? x[k] : 0.f; };
        const float a = g (i - 1), b = g (i), c = g (i + 1), d = g (i + 2);
        return b + 0.5f * f * (c - a + f * (2.f * a - 5.f * b + 4.f * c - d + f * (3.f * (b - c) + d - a)));
    }

    // PSOLA analiz işaretleri: perdeli bölgede f0'a göre ilerler, her işaret alçak geçirilmiş sinyalin yerel tepesine oturur; perdesizde 5 ms'de bir
    inline std::vector<int> pitchMarks (const std::vector<float>& x, double sr, const Track& tr, float med)
    {
        const int n = (int) x.size();
        const double fc = juce::jlimit (300.0, 1200.0, 2.5 * (med > 0.f ? (double) med : 150.0));
        std::vector<float> lp (x.size());
        float mx = 0.f, mn = 0.f;
        { const float a = 1.f - std::exp (-juce::MathConstants<float>::twoPi * (float) (fc / sr)); float s1 = 0.f, s2 = 0.f;
          for (int i = 0; i < n; ++i) { s1 += a * (x[(size_t) i] - s1); s2 += a * (s1 - s2); lp[(size_t) i] = s2; mx = juce::jmax (mx, s2); mn = juce::jmin (mn, s2); } }
        const float pol = mx >= -mn ? 1.f : -1.f;
        auto fAt = [&] (int t) { if (tr.f0.empty()) return 0.f; const int k = juce::jlimit (0, (int) tr.f0.size() - 1, (int) std::lround ((double) (t - tr.off) / (double) tr.hop)); return tr.f0[(size_t) k]; };
        std::vector<int> m { 0 };
        int p = 0; bool pv = fAt (0) > 0.f;
        while (p < n)
        {
            const float f = fAt (p);
            const bool v = f > 0.f;
            const double T = v ? sr / (double) f : 0.005 * sr;
            int q = p + juce::jmax (2, (int) std::lround (T));
            if (q >= n) break;
            if (v)
            {
                const int w = (int) ((pv ? 0.3 : 0.5) * T), a = juce::jmax (p + 1, q - w), b = juce::jmin (n - 1, q + w);
                float best = -1e30f; int bq = q;
                for (int k = a; k <= b; ++k) if (pol * lp[(size_t) k] > best) { best = pol * lp[(size_t) k]; bq = k; }
                q = bq;
            }
            m.push_back (q); p = q; pv = v;
        }
        return m;
    }

    // Formant korumalı perde değiştirme (TD-PSOLA). ratio[kare]: perde oranı, fs: formant oranı (1 = aynı vokal trakt). y: N örnek, kaynakla zaman hizalı.
    inline void psola (const std::vector<float>& src, const std::vector<int>& mk, const Track& tr, const std::vector<float>& ratio, float fs,
                       double sr, float wanderCents, double wr1, double wp1, double wr2, double wp2, int N, std::vector<float>& y)
    {
        const int n = (int) src.size(), M = (int) mk.size(), F = (int) tr.f0.size();
        std::vector<float> ws ((size_t) N, 0.f);
        y.assign ((size_t) N, 0.f);
        auto voiced = [&] (int t) { if (F == 0) return false; return tr.f0[(size_t) juce::jlimit (0, F - 1, (int) std::lround ((double) (t - tr.off) / (double) tr.hop))] > 0.f; };
        double ts = 0.0; int mi = 0;
        while (ts < (double) n)
        {
            while (mi + 1 < M && std::abs ((double) mk[(size_t) mi + 1] - ts) <= std::abs ((double) mk[(size_t) mi] - ts)) ++mi;
            const int c = mk[(size_t) mi];
            const double Tin = juce::jmax (2.0, M < 2 ? 0.005 * sr : (double) (mk[(size_t) juce::jmin (M - 1, mi + 1)] - mk[(size_t) juce::jmax (0, mi - 1)]) / (mi > 0 && mi + 1 < M ? 2.0 : 1.0));
            float r = 1.f;
            if (voiced (c) && F > 0)
            {
                const float pos = juce::jlimit (0.f, (float) F - 1.f, (float) ((ts - (double) tr.off) / (double) tr.hop));
                const int k0 = (int) pos;
                r = ratio[(size_t) k0] + (ratio[(size_t) juce::jmin (F - 1, k0 + 1)] - ratio[(size_t) k0]) * (pos - (float) k0);
                const double tt = ts / sr, wd = (std::sin (6.2831853 * wr1 * tt + wp1) + 0.6 * std::sin (6.2831853 * wr2 * tt + wp2)) / 1.6;
                r *= (float) std::pow (2.0, wd * (double) wanderCents / 1200.0);
            }
            const double Tout = Tin / (double) juce::jlimit (0.5f, 2.5f, r), Lh = juce::jmax (2.0, juce::jmax (Tin / (double) fs, Tout));
            const int p0 = juce::jmax (0, (int) std::ceil (ts - Lh)), p1 = juce::jmin (N - 1, (int) std::floor (ts + Lh));
            for (int p = p0; p <= p1; ++p)
            {
                const double j = (double) p - ts;
                const float w = 0.5f + 0.5f * (float) std::cos (juce::MathConstants<double>::pi * j / Lh);
                y[(size_t) p] += w * hermite (src.data(), n, (double) c + (double) fs * j);
                ws[(size_t) p] += w;
            }
            ts += Tout;
        }
        for (int i = 0; i < N; ++i) y[(size_t) i] /= juce::jmax (ws[(size_t) i], 0.25f);
    }

    // Ses karakterleri. hz: hedef perde ortası (0 = kaynakla aynı), fs: formant oranı (vokal trakt boyu: <1 iri adam, >1 kadın / çocuk), lp / hp: Hz (0 = yok),
    // lowDb / highDb: 140 Hz / 5 kHz tepe, dist: mesafe (0 yakın, 1 uzak), level: göreli seviye
    struct Char { float hz, fs, lp, hp, lowDb, highDb, dist, level; };
    inline const Char& charOf (int i)
    {
        static const Char c[8] = {
            {   0.f, 1.00f,    0.f,    0.f,  0.f,  0.f,  0.00f, 1.00f },   // 0 yakın
            { 110.f, 0.88f,    0.f,    0.f,  2.f,  0.f,  0.15f, 1.00f },   // 1 erkek
            { 230.f, 1.17f,    0.f,    0.f,  0.f,  1.f,  0.15f, 0.90f },   // 2 kadın
            { 380.f, 1.30f,    0.f,  180.f, -2.f,  1.f,  0.20f, 0.80f },   // 3 çocuk
            {   0.f, 1.00f, 4200.f,  200.f,  0.f, -1.f,  1.00f, 0.75f },   // 4 uzaktan
            {  95.f, 0.80f, 3000.f,    0.f,  3.f, -2.f,  0.60f, 0.90f },   // 5 derin erkek
            {   0.f, 0.95f, 2200.f,    0.f,  2.f, -3.f,  0.50f, 0.90f },   // 6 boğuk
            { 170.f, 1.07f,    0.f,    0.f,  0.f,  1.f,  0.30f, 1.00f }    // 7 bağıran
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
        std::vector<float> bus ((size_t) N, 0.f), src = srcIn, y;
        const int fe = juce::jmin (n / 2, (int) (0.003 * sr));
        for (int i = 0; i < fe; ++i) { const float g = (float) i / (float) fe; src[(size_t) i] *= g; src[(size_t) (n - 1 - i)] *= g; }
        double se0 = 0.0;
        for (int i = 0; i < n; ++i) se0 += (double) src[(size_t) i] * src[(size_t) i];
        const float srcRms = (float) std::sqrt (se0 / (double) juce::jmax (1, n));

        const auto tr = trackPitch (src, sr);
        const float med = medianF0 (tr);
        if (scaleIdx < 0 || scaleIdx > 23) scaleIdx = detectScale (tr);
        const int key = scaleIdx % 12; const bool minor = scaleIdx >= 12;
        const auto marks = pitchMarks (src, sr, tr, med);
        const int F = (int) tr.f0.size();

        // her kare için MIDI ve "aynı nota" ortalaması: gam kaydırması notaya göre verilir, doğal vibrato / kayma korunur (kare başına gama oturtma robot gibi duyulur)
        std::vector<float> mid ((size_t) F, 0.f), msm ((size_t) F, 0.f), rf ((size_t) F, 1.f);
        for (int f = 0; f < F; ++f) if (tr.f0[(size_t) f] > 0.f) mid[(size_t) f] = 69.f + 12.f * std::log2 (tr.f0[(size_t) f] / 440.f);
        for (int f = 0; f < F; ++f)
        {
            if (mid[(size_t) f] == 0.f) continue;
            float s = 0.f; int c = 0;
            for (int k = juce::jmax (0, f - 5); k <= juce::jmin (F - 1, f + 5); ++k)
                if (mid[(size_t) k] != 0.f && std::abs (mid[(size_t) k] - mid[(size_t) f]) < 1.5f) { s += mid[(size_t) k]; ++c; }
            msm[(size_t) f] = s / (float) c;
        }
        const float medM = med > 0.f ? 69.f + 12.f * std::log2 (med / 440.f) : 0.f, smA = 1.f - std::exp (-1.f / 4.f);

        static const int order[8] = { 0, 2, 1, 7, 3, 4, 6, 5 }, harm[8] = { 0, 2, 4, 0, -3, 5, -2, 4 };   // karakter sırası / HARMONY derece kaydırması
        auto gcd = [] (int a, int b) { while (b) { const int t = a % b; a = b; b = t; } return a; };
        int step = juce::jmax (1, (int) std::lround (0.618034 * voices));
        while (gcd (step, voices) != 1) ++step;

        for (int v = 0; v < voices; ++v)
        {
            const auto& ch = charOf (order[v & 7]);
            const auto u = (std::uint32_t) v;
            const float r1 = hash01 (u, 1), r2 = hash01 (u, 2), r3 = hash01 (u, 3), r4 = hash01 (u, 4);

            // perde: karaktere göre hedef (kaynağın medyanına göre, aşırı kaymaz) + kişisel sapma; formant ayrı
            float semis = 0.f;
            if (ch.hz > 0.f && med > 0.f) semis = juce::jlimit (-6.f, 10.f, 12.f * std::log2 (ch.hz / med));
            semis += (hash01 (u, 8) * 2.f - 1.f) * (0.4f + 1.6f * rnd);
            const int shiftDeg = mode == 1 ? harm[v & 7] : 0;
            if (med > 0.f)
            {
                float shMed = snapScale (medM + semis, key, minor, shiftDeg) - medM;
                while (shMed > 14.f) { semis -= 12.f; shMed -= 12.f; }
                while (shMed < -9.f) { semis += 12.f; shMed += 12.f; }
            }
            const float fs = juce::jlimit (0.7f, 1.45f, ch.fs * (1.f + (hash01 (u, 7) * 2.f - 1.f) * (0.03f + 0.04f * rnd)));
            const float detune = (r2 * 2.f - 1.f) * (6.f + 20.f * rnd) / 1200.f;
            { float ssh = 0.f, last = 0.f; bool init = false;
              for (int f = 0; f < F; ++f)
              {
                  if (tr.f0[(size_t) f] > 0.f)
                  {
                      const float sh = snapScale (msm[(size_t) f] + semis, key, minor, shiftDeg) - msm[(size_t) f];
                      if (! init) { ssh = sh; init = true; } else ssh += smA * (sh - ssh);
                      last = ssh;
                  }
                  rf[(size_t) f] = juce::jlimit (0.6f, 2.2f, std::pow (2.f, last / 12.f + detune));
              } }

            psola (src, marks, tr, rf, fs, sr, 8.f + 22.f * rnd, 0.3 + 1.0 * (double) hash01 (u, 9), 6.28 * (double) hash01 (u, 10), 1.3 + 2.0 * (double) hash01 (u, 11), 6.28 * (double) hash01 (u, 12), N, y);

            // karakter EQ'su (tüm bölge, durumlu süzgeçler)
            const float dist = juce::jlimit (0.f, 1.f, ch.dist * (0.7f + 0.6f * r3));
            Biquad hp, lp1, lp2, far, lo, hi, tame, top;
            if (ch.hp > 0.f) hp.set (true, ch.hp, sr);
            if (ch.lp > 0.f) { lp1.set (false, ch.lp, sr); lp2.set (false, ch.lp, sr); }
            const double fc = juce::jmin (0.45 * sr, 18000.0 * std::pow (0.14, (double) (depth * dist)));
            if (depth * dist > 0.02f) far.set (false, fc, sr);
            if (std::abs (ch.lowDb) > 0.1f) lo.setPeak (140.0, 0.7, ch.lowDb, sr);
            if (std::abs (ch.highDb) > 0.1f) hi.setPeak (5000.0, 0.7, ch.highDb, sr);
            tame.setPeak (3300.0, 0.8, -1.5 - 6.0 * juce::jmax (0.f, fs - 1.f), sr);   // yükselen formantlı seslerde sert 3 kHz bölgesini yumuşat
            if (10500.0 < 0.45 * sr) top.set (false, 10500.0, sr);
            double ve = 0.0;
            for (int i = 0; i < N; ++i)
            {
                float s = hi.process (lo.process (far.process (lp2.process (lp1.process (hp.process (y[(size_t) i]))))));
                s = top.process (tame.process (s));
                if (mode == 0) s = std::tanh (1.25f * s) / 1.25f;   // OMG: bağıran, çok hafif doygun
                y[(size_t) i] = s;
                if (i < n) ve += (double) s * s;
            }

            // her ses aynı RMS'e getirilir (tek bir ince ses diğerlerini bastırmasın), sonra karakter seviyesi
            const float vr = (float) std::sqrt (ve / (double) juce::jmax (1, n));
            const float lv = ch.level * std::pow (10.f, (r4 * 2.f - 1.f) * rnd * 3.f / 20.f) * (1.f - 0.35f * depth * dist) * (vr > 1e-9f ? juce::jlimit (0.2f, 5.f, srcRms / vr) : 1.f);

            // konum: sesler arası eşit aralıklı, karakterlerden bağımsız dağılım (aynı karakter aynı yanda toplanmaz)
            const float gpos = ((float) ((v * step) % voices) + 0.5f) / (float) voices * 2.f - 1.f;
            const float pan = juce::jlimit (-1.f, 1.f, (0.4f + 0.6f * depth) * gpos), th = (pan + 1.f) * juce::MathConstants<float>::pi * 0.25f;
            const float gl = juce::MathConstants<float>::sqrt2 * std::cos (th), gr = juce::MathConstants<float>::sqrt2 * std::sin (th);
            const float haas = depth * 0.005f * gpos;   // uzak kulak 0..5 ms gecikir
            const int dl = haas > 0.f ? juce::roundToInt (haas * (float) sr) : 0, dr = haas < 0.f ? juce::roundToInt (-haas * (float) sr) : 0;
            const float send = depth * (0.08f + 0.92f * dist);
            const double dly = (double) rnd * r1 * 0.09 * sr;                  // Randomness 0 = hiç gecikme yok
            const double lfoAmp = (double) rnd * 0.0015 * sr, lfoW = juce::MathConstants<double>::twoPi * (0.3 + 0.9 * (double) hash01 (u, 5)) / sr;
            double ls = std::sin (6.2831853 * (double) hash01 (u, 6)), lc = std::cos (6.2831853 * (double) hash01 (u, 6));
            const double rs = std::sin (lfoW), rc = std::cos (lfoW);
            const double tw = juce::MathConstants<double>::twoPi * (0.6 + 1.4 * (double) hash01 (u, 13)) / sr;
            double ts2 = std::sin (6.2831853 * (double) hash01 (u, 14)), tc2 = std::cos (6.2831853 * (double) hash01 (u, 14));
            const double trs = std::sin (tw), trc = std::cos (tw);

            for (int i = 0; i < N; ++i)
            {
                const double t = (double) i - dly - lfoAmp * ls;
                { const double nls = ls * rc + lc * rs; lc = lc * rc - ls * rs; ls = nls; }
                { const double nts = ts2 * trc + tc2 * trs; tc2 = tc2 * trc - ts2 * trs; ts2 = nts; }
                const float s = hermite (y.data(), N, t) * lv * (1.f + 0.15f * rnd * (float) ts2);   // hafif doğal genlik dalgalanması
                oL[(size_t) (i + dl)] += s * gl;
                oR[(size_t) (i + dr)] += s * gr;
                bus[(size_t) i] += s * send;
            }
        }

        // uzaktaki seslerin ortak reverb'ü (Depth ile gönderilir)
        {
            std::vector<float> rl = bus, rr = bus;
            juce::Reverb rv;
            rv.setSampleRate (sr);
            juce::Reverb::Parameters p;
            p.roomSize = 0.65f; p.damping = 0.6f; p.wetLevel = 0.28f; p.dryLevel = 0.f; p.width = 1.f; p.freezeMode = 0.f;
            rv.setParameters (p);
            rv.processStereo (rl.data(), rr.data(), N);
            for (int i = 0; i < N; ++i) { oL[(size_t) i] += rl[(size_t) i]; oR[(size_t) i] += rr[(size_t) i]; }
        }
        oL.resize ((size_t) N); oR.resize ((size_t) N);

        // sol / sağ enerji dengesi (bir yan baskın kalmasın)
        double el = 0.0, er = 0.0;
        for (int i = 0; i < n; ++i) { el += (double) oL[(size_t) i] * oL[(size_t) i]; er += (double) oR[(size_t) i] * oR[(size_t) i]; }
        if (el > 1e-12 && er > 1e-12)
        {
            const float bal = juce::jlimit (0.75f, 1.33f, (float) std::pow (er / el, 0.25));
            for (int i = 0; i < N; ++i) { oL[(size_t) i] *= bal; oR[(size_t) i] /= bal; }
        }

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