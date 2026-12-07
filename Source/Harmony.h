#pragma once
#include "PluginProcessor.h"

// Harmony: kaynak bölgenin (mono) akort edilmiş armoni sesleri, worker thread'inde ÖNCEDEN render edilir.
// Lead = kuru ses (çıkışta zaten var); render sadece armoni seslerini üretir, üstüne eklenir. Her ses: notaya göre seçilen akor tonu (3'lü / 6'lı / 5'li / oktav), perdeyle birlikte hareket eden formant,
// 8-40 ms insan gecikmesi, kendi panı. Armoni, lead'in GERÇEK perdesine göre kurulur (gam derecesi aralığı), vibrato ve akort kayması lead ile aynı gider.
namespace harmony
{
    // f0[i]: Hz (0 = perdesiz). Kare merkezi = off + i * hop (örnek)
    struct Track { std::vector<float> f0; int hop = 1, off = 0; };

    // YIN hatalarını ayıklar: oktav hataları medyana çekilir, <=5 karelik perde boşlukları köprülenir (vokal ortasında perde kaybı = patlama / cızırtı), 3 kareden kısa perdeli parçalar atılır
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
            if (t.f0[(size_t) f] > 0.f) { ++f; continue; }
            int e = f; while (e < F && t.f0[(size_t) e] <= 0.f) ++e;
            if (f > 0 && e < F && e - f <= 5)
            {
                const float a = t.f0[(size_t) f - 1], b = t.f0[(size_t) e];
                if (std::abs (std::log2 (b / a)) < 0.25f)
                    for (int k = f; k < e; ++k) t.f0[(size_t) k] = a * std::pow (b / a, (float) (k - f + 1) / (float) (e - f + 1));
            }
            f = e;
        }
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
        if (tot < 5.f) return -1;   // yeterli perde yok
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

    // Gam dereceleri: dg = oktav * 7 + derece (0..6). Majör / doğal minör.
    inline const int* scaleSteps (bool minor) { static const int maj[7] = { 0, 2, 4, 5, 7, 9, 11 }, mnr[7] = { 0, 2, 3, 5, 7, 8, 10 }; return minor ? mnr : maj; }

    // m (MIDI, kesirli) -> en yakın gam derecesi
    inline int degOf (float m, int key, bool minor)
    {
        const int* S = scaleSteps (minor);
        const float rel = m - (float) key;
        const int oct = (int) std::floor (rel / 12.f);
        const float r = rel - 12.f * (float) oct;
        int bd = 0; float bdist = 1e9f;
        for (int d = 0; d <= 7; ++d)
        {
            const float dist = std::abs (r - (d == 7 ? 12.f : (float) S[d]));
            if (dist < bdist) { bdist = dist; bd = d; }
        }
        return oct * 7 + bd;
    }

    inline float degMidi (int dg, int key, bool minor)
    {
        const int o = (int) std::floor ((float) dg / 7.f), d = dg - 7 * o;
        return (float) key + 12.f * (float) o + (float) scaleSteps (minor)[d];
    }

    // Lead notasının derecesine göre akor: majör I / V / IV, minör i / VII / iv / VI (hepsi majör ya da minör üçlü, eksilmiş akor yok).
    // Ses sayısına (V) göre hedef dağılım (derece kaydırması, - aşağı / + yukarı, +-7 = oktav): 2-4 seste bile hem kalın (aşağı) hem ince (yukarı, +7) ses var.
    // Hedef, o anki akorun en yakın tonuna oturur (sesler aynı akorun tonu: 2'li / tritone çarpışması yok). Aynı hedef iki kez yazılırsa o parça çift seslendirilir (koro).
    // En yüksek hedef +7 (oktav): ratio <= 2.0, sınırlara takılıp yanlış notaya düşen ses olmaz.
    inline int harmOffset (int dg, int v, int V, bool minor)
    {
        static const int T[8][8] = { { 2 }, { -5, 7 }, { -5, 2, 7 }, { -5, -3, 2, 7 }, { -5, -3, 2, 4, 7 }, { -7, -5, -3, 2, 4, 7 }, { -7, -5, -3, 2, 2, 4, 7 }, { -7, -5, -3, 2, 2, 4, 7, 7 } };
        static const int rMaj[7] = { 0, 4, 0, 3, 0, 3, 4 }, rMin[7] = { 0, 6, 0, 3, 0, 5, 6 };
        const int d = ((dg % 7) + 7) % 7, r = (minor ? rMin : rMaj)[d];
        const int* t = T[juce::jlimit (1, 8, V) - 1];
        int used[8] = {};
        for (int i = 0; i <= juce::jmin (v, 7); ++i)
        {
            int best = 7; float bs = 1e9f;
            for (int x = -7; x <= 7; ++x)
            {
                const int e = (((d + x) - r) % 7 + 7) % 7;
                if (x == 0 || ! (e == 0 || e == 2 || e == 4)) continue;
                float sc = (float) std::abs (x - t[i]);
                for (int k = 0; k < i; ++k) if (used[k] == x && t[k] != t[i]) sc += 3.f;   // aynı notaya iki farklı parça düşmesin
                if (sc < bs) { bs = sc; best = x; }
            }
            used[i] = best;
        }
        return used[juce::jmin (v, 7)];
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

    // PSOLA analiz işaretleri: perdeli bölgede f0'a göre ilerler, işaret alçak geçirilmiş sinyalin yerel tepesine oturur, sonra bir önceki periyotla
    // normalize çapraz ilinti ile ±T/12 içinde inceltilir (işaret titreşimi = pürüz / robot sesin ana kaynağı). Perdesizde 5 ms'de bir
    inline std::vector<int> pitchMarks (const std::vector<float>& x, double sr, const Track& tr, float med)
    {
        const int n = (int) x.size();
        const double f0 = med > 0.f ? (double) med : 150.0, fc = juce::jlimit (300.0, 1200.0, 2.5 * f0), fc2 = juce::jlimit (800.0, 2500.0, 6.0 * f0);
        std::vector<float> lp (x.size()), lq (x.size());
        float mx = 0.f, mn = 0.f;
        { const float a = 1.f - std::exp (-juce::MathConstants<float>::twoPi * (float) (fc / sr)), a2 = 1.f - std::exp (-juce::MathConstants<float>::twoPi * (float) (fc2 / sr));
          float s1 = 0.f, s2 = 0.f, q1 = 0.f, q2 = 0.f;
          for (int i = 0; i < n; ++i)
          {
              s1 += a * (x[(size_t) i] - s1); s2 += a * (s1 - s2); lp[(size_t) i] = s2; mx = juce::jmax (mx, s2); mn = juce::jmin (mn, s2);
              q1 += a2 * (x[(size_t) i] - q1); q2 += a2 * (q1 - q2); lq[(size_t) i] = q2;
          } }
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
                if (pv && m.size() >= 2)   // bir önceki işaretin dalga şekline en çok benzeyen konum
                {
                    const int Ti = juce::jmax (8, (int) std::lround (T)), hw = Ti / 2, s = juce::jmax (1, Ti / 12), pm = m.back();
                    float bs = -1e30f; int bo = 0;
                    for (int o = -s; o <= s; ++o)
                    {
                        const int c = q + o;
                        if (c - hw < 0 || c + hw >= n || pm - hw < 0) continue;
                        float sxy = 0.f, syy = 1e-9f;
                        for (int k = -hw; k < hw; ++k) { const float a2 = lq[(size_t) (pm + k)], b2 = lq[(size_t) (c + k)]; sxy += a2 * b2; syy += b2 * b2; }
                        const float sc = sxy / std::sqrt (syy);
                        if (sc > bs) { bs = sc; bo = o; }
                    }
                    q += bo;
                    if (q <= p) q = p + 2;
                }
            }
            m.push_back (q); p = q; pv = v;
        }
        return m;
    }

    // Formant ayarlı perde değiştirme (TD-PSOLA). ratio[kare]: perde oranı, fsv[kare]: formant oranı (1 = aynı vokal trakt). y: N örnek, kaynakla zaman hizalı.
    // Perdesiz karelerde oran 1, formant 1 (tıslama / nefes olduğu gibi geçer).
    inline void psola (const std::vector<float>& src, const std::vector<int>& mk, const Track& tr, const std::vector<float>& ratio, const std::vector<float>& fsv,
                       double sr, float wanderCents, double wr1, double wp1, double wr2, double wp2, int N, std::vector<float>& y)
    {
        const int n = (int) src.size(), M = (int) mk.size(), F = (int) tr.f0.size();
        std::vector<float> ws ((size_t) N, 0.f);
        y.assign ((size_t) N, 0.f);
        double ts = 0.0; int mi = 0;
        while (ts < (double) n)
        {
            while (mi + 1 < M && std::abs ((double) mk[(size_t) mi + 1] - ts) <= std::abs ((double) mk[(size_t) mi] - ts)) ++mi;
            const int c = mk[(size_t) mi];
            const double Tin = juce::jmax (2.0, M < 2 ? 0.005 * sr : (double) (mk[(size_t) juce::jmin (M - 1, mi + 1)] - mk[(size_t) juce::jmax (0, mi - 1)]) / (mi > 0 && mi + 1 < M ? 2.0 : 1.0));
            float r = 1.f, fs = 1.f;
            if (F > 0)
            {
                const float pos = juce::jlimit (0.f, (float) F - 1.f, (float) ((ts - (double) tr.off) / (double) tr.hop));
                const int k0 = (int) pos, k1 = juce::jmin (F - 1, k0 + 1);
                if (tr.f0[(size_t) juce::jmin (F - 1, (int) std::lround (pos))] > 0.f)
                {
                    const float fr = pos - (float) k0;
                    r = ratio[(size_t) k0] + (ratio[(size_t) k1] - ratio[(size_t) k0]) * fr;
                    fs = fsv[(size_t) k0] + (fsv[(size_t) k1] - fsv[(size_t) k0]) * fr;
                    const double tt = ts / sr, wd = (std::sin (6.2831853 * wr1 * tt + wp1) + 0.6 * std::sin (6.2831853 * wr2 * tt + wp2)) / 1.6;
                    r *= (float) std::pow (2.0, wd * (double) wanderCents / 1200.0);
                }
            }
            const double Tout = Tin / (double) juce::jlimit (0.5f, 2.5f, r), Lh = juce::jmax (2.0, juce::jmax (Tin / (double) fs, 0.7 * Tout));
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
        for (int i = 0; i < N; ++i) y[(size_t) i] /= juce::jmax (ws[(size_t) i], 0.05f);
    }

    // src: mono bölge. Çıkış N = src + tailN örnek, stereo: SADECE armoni sesleri. Lead = kuru ses, zaten çıkışta (render'a lead koymak onu ikinci kez ekleyip +6 dB yapıyor, armonileri bastırıyordu).
    // voices 1..8, scaleIdx 0..23, width / human 0..1 (width: stereo açıklık, human: zamanlama + perde dalgası + vibrato bağımsızlığı).
    inline void render (const std::vector<float>& srcIn, double sr, int voices, int scaleIdx, float width, float human, int tailN,
                        std::vector<float>& oL, std::vector<float>& oR)
    {
        const int n = (int) srcIn.size(), N = n + tailN;
        voices = juce::jlimit (1, 8, voices); width = juce::jlimit (0.f, 1.f, width); human = juce::jlimit (0.f, 1.f, human);
        oL.assign ((size_t) N, 0.f); oR = oL;
        std::vector<float> src = srcIn, y;
        const int fe = juce::jmin (n / 2, (int) (0.003 * sr));
        for (int i = 0; i < fe; ++i) { const float g = (float) i / (float) fe; src[(size_t) i] *= g; src[(size_t) (n - 1 - i)] *= g; }
        double se0 = 0.0;
        for (int i = 0; i < n; ++i) se0 += (double) src[(size_t) i] * src[(size_t) i];
        const float srcRms = (float) std::sqrt (se0 / (double) juce::jmax (1, n));

        const auto tr = trackPitch (src, sr);
        const int F = (int) tr.f0.size();
        const float med = medianF0 (tr);
        int nv = 0; for (float f : tr.f0) if (f > 0.f) ++nv;
        if (med <= 0.f || nv < 5) return;   // perde bulunamadı: armoni yok (lead kuru sesten gelir)
        if (scaleIdx < 0 || scaleIdx > 23) scaleIdx = juce::jmax (0, detectScale (tr));
        const int key = scaleIdx % 12; const bool minor = scaleIdx >= 12;
        const auto marks = pitchMarks (src, sr, tr, med);

        // kare başına nota ortalaması (doğal vibrato notayı kaydırmasın) -> gam derecesi; 4 kareden (40 ms) kısa dereceler komşuya katılır
        const int NONE = -1000000;
        std::vector<float> mid ((size_t) F, 0.f), msm ((size_t) F, 0.f), dev ((size_t) F, 0.f);
        std::vector<int> dg ((size_t) F, NONE);
        for (int f = 0; f < F; ++f) if (tr.f0[(size_t) f] > 0.f) mid[(size_t) f] = 69.f + 12.f * std::log2 (tr.f0[(size_t) f] / 440.f);
        for (int f = 0; f < F; ++f)
        {
            if (mid[(size_t) f] == 0.f) continue;
            float s = 0.f; int c = 0;
            for (int k = juce::jmax (0, f - 5); k <= juce::jmin (F - 1, f + 5); ++k)
                if (mid[(size_t) k] != 0.f && std::abs (mid[(size_t) k] - mid[(size_t) f]) < 1.5f) { s += mid[(size_t) k]; ++c; }
            msm[(size_t) f] = s / (float) c;
            dg[(size_t) f] = degOf (msm[(size_t) f], key, minor);
            dev[(size_t) f] = juce::jlimit (-0.4f, 0.4f, mid[(size_t) f] - msm[(size_t) f]);   // lead'in vibratosu (yarım ses)
        }
        for (int f = 0; f < F;)
        {
            if (dg[(size_t) f] == NONE) { ++f; continue; }
            int e = f; while (e < F && dg[(size_t) e] == dg[(size_t) f]) ++e;
            if (e - f < 4)
            {
                const int rep = f > 0 && dg[(size_t) f - 1] != NONE ? dg[(size_t) f - 1] : (e < F && dg[(size_t) e] != NONE ? dg[(size_t) e] : dg[(size_t) f]);
                for (int k = f; k < e; ++k) dg[(size_t) k] = rep;
            }
            f = e;
        }

        // kare başına ses seviyesi: perdeli 1, perdesiz (ünsüz / nefes) 0.4. Sadece sesli harf taşıyan armoni robot gibi duyulur (gerçek koro ünsüzleri de söyler).
        // Geçişler yumuşatılır (10 ms'lik sert açma-kapama = kapı sesi / robot)
        const float unvoicedGain = 0.4f;
        std::vector<float> vg ((size_t) F), vt ((size_t) F);
        for (int f = 0; f < F; ++f) vg[(size_t) f] = tr.f0[(size_t) f] > 0.f ? 1.f : unvoicedGain;
        for (int pass = 0; pass < 2; ++pass)
        {
            for (int f = 0; f < F; ++f) vt[(size_t) f] = 0.25f * vg[(size_t) juce::jmax (0, f - 1)] + 0.5f * vg[(size_t) f] + 0.25f * vg[(size_t) juce::jmin (F - 1, f + 1)];
            vg = vt;
        }

        // armoni seviyesi: tüm seslerin toplamı (Seviye 1.0'da) lead ile aynı RMS civarı. Seviye 1.5'te ~ +3.5 dB
        const float smA = 1.f - std::exp (-1.f / 4.f), a0 = 1.1f / std::sqrt ((float) voices);
        // formant: perdeyi kısmen izler (fizyolojik: kadın/erkek farkı ~ perde farkının %25-35'i). Lead zaten tizse (>250 Hz) yukarı formant payı azalır (cüce / sincap sesi olmasın),
        // aşağı yönde daha az iner (mağara sesi olmasın)
        const float kUp = 0.34f - 0.16f * juce::jlimit (0.f, 1.f, (med - 130.f) / 180.f), kDn = 0.26f;
        std::vector<float> rf ((size_t) F, 1.f), fsv ((size_t) F, 1.f);

        for (int v = 0; v < voices; ++v)
        {
            const auto u = (std::uint32_t) v;
            const float detune = (hash01 (u, 2) * 2.f - 1.f) * (3.f + 10.f * human) / 1200.f;
            const float fsVar = 1.f + (hash01 (u, 7) * 2.f - 1.f) * (0.015f + 0.025f * human);
            // her sesin vibratosu lead'inkinden farklı derinlik / faz taşır (hepsi aynı vibratoyla = kilitli, yapay)
            const float sv = 0.5f + 0.5f * human, va = 1.f + (hash01 (u, 5) * 2.f - 1.f) * 0.5f * sv;
            const int vd = (int) std::lround (hash01 (u, 6) * 4.f * sv);
            float ssum = 0.f; int scnt = 0;
            { float ssh = 0.f, last = 0.f; bool init = false;
              for (int f = 0; f < F; ++f)
              {
                  if (dg[(size_t) f] != NONE)
                  {
                      const int g0 = dg[(size_t) f];
                      const float sh = degMidi (g0 + harmOffset (g0, v, voices, minor), key, minor) - degMidi (g0, key, minor);   // lead'e göre gam aralığı (yarım ses)
                      if (! init) { ssh = sh; init = true; } else ssh += smA * (sh - ssh);
                      last = ssh; ssum += last; ++scnt;
                  }
                  const float vib = va * dev[(size_t) juce::jlimit (0, F - 1, f - vd)] - dev[(size_t) f];
                  rf[(size_t) f] = juce::jlimit (0.5f, 2.2f, std::pow (2.f, (last + vib) / 12.f + detune));
                  fsv[(size_t) f] = juce::jlimit (0.82f, 1.22f, std::pow (2.f, (last > 0.f ? kUp : kDn) * last / 12.f) * fsVar);
              } }
            const float sm = scnt > 0 ? ssum / (float) scnt : 0.f;   // sesin ortalama kayması (yarım ses)

            psola (src, marks, tr, rf, fsv, sr, 3.f + 8.f * human, 0.4 + 0.8 * (double) hash01 (u, 9), 6.28 * (double) hash01 (u, 10), 1.5 + 2.0 * (double) hash01 (u, 11), 6.28 * (double) hash01 (u, 12), N, y);

            // EQ: tiz sesler cılız / burunsu duyulur -> gövde (380 Hz) ekle, 3.3 kHz kes. Pes sesler boğuk -> gövdeyi azalt, sunuşu (3.3 kHz) koru
            const float up = juce::jlimit (0.f, 1.f, sm / 12.f), dn = juce::jlimit (0.f, 1.f, -sm / 9.f);
            Biquad hp, body, tame, hi, top;
            hp.set (true, 70.0, sr);
            body.setPeak (380.0, 0.7, 2.5 * up - 1.5 * dn, sr);
            tame.setPeak (3300.0, 0.8, -2.0 - 2.0 * up + 1.5 * dn, sr);
            hi.setPeak (6500.0, 0.7, -3.0, sr);   // lead'in arkasına yerleşsin, tıslama öne çıkmasın
            if (10000.0 < 0.45 * sr) top.set (false, 10000.0, sr);
            for (int i = 0; i < N; ++i)
            {
                const float pos = juce::jlimit (0.f, (float) F - 1.f, (float) ((double) (i - tr.off) / (double) tr.hop));
                const int k0 = (int) pos, k1 = juce::jmin (F - 1, k0 + 1);
                const float gate = vg[(size_t) k0] + (vg[(size_t) k1] - vg[(size_t) k0]) * (pos - (float) k0);
                y[(size_t) i] = top.process (hi.process (tame.process (body.process (hp.process (y[(size_t) i] * gate)))));
            }

            // seviye: kapı + EQ SONRASI RMS'i kaynağa göre ayarla (önceden ölçmek perdesiz kısmı ve EQ'yu hesaba katmıyordu). Tiz sesler biraz kısık (gerçek korolarda öyle)
            double ve = 0.0;
            for (int i = 0; i < n; ++i) ve += (double) y[(size_t) i] * y[(size_t) i];
            const float vr = (float) std::sqrt (ve / (double) juce::jmax (1, n));
            const float reg = std::pow (10.f, -0.2f * juce::jmax (0.f, sm - 4.f) / 20.f);
            const float lv = a0 * reg * std::pow (10.f, (hash01 (u, 4) * 2.f - 1.f) * human * 1.5f / 20.f) * (vr > 1e-9f ? juce::jlimit (0.2f, 5.f, srcRms / vr) : 1.f);

            // konum: sırayla sağ / sol, dışa doğru; Width 0 = hepsi ortada
            const float side = (v & 1) ? -1.f : 1.f, pan = juce::jlimit (-0.95f, 0.95f, side * width * (0.3f + 0.2f * (float) (v / 2)));
            const float th = (pan + 1.f) * juce::MathConstants<float>::pi * 0.25f;
            const float gl = juce::MathConstants<float>::sqrt2 * std::cos (th), gr = juce::MathConstants<float>::sqrt2 * std::sin (th);
            const double dly = (0.008 + 0.004 * (double) v + 0.006 * (double) human * (double) hash01 (u, 1)) * sr;   // sesler arası ≥4 ms: sürekli tarak süzgeci oluşmaz
            const double tw = juce::MathConstants<double>::twoPi * (0.6 + 1.4 * (double) hash01 (u, 13)) / sr;
            double ts2 = std::sin (6.2831853 * (double) hash01 (u, 14)), tc2 = std::cos (6.2831853 * (double) hash01 (u, 14));
            const double trs = std::sin (tw), trc = std::cos (tw);
            for (int i = 0; i < N; ++i)
            {
                { const double nts = ts2 * trc + tc2 * trs; tc2 = tc2 * trc - ts2 * trs; ts2 = nts; }
                const float s = hermite (y.data(), N, (double) i - dly) * lv * (1.f + 0.06f * human * (float) ts2);   // hafif genlik dalgalanması
                oL[(size_t) i] += s * gl;
                oR[(size_t) i] += s * gr;
            }
        }

        const int fi = juce::jmin (N / 4, (int) (0.002 * sr)), fo = juce::jmin (N / 4, (int) (0.05 * sr));
        for (int i = 0; i < N; ++i)
        {
            float k = 1.f;
            if (i < fi) k *= (float) i / (float) fi;
            if (N - 1 - i < fo) { const float c = std::cos (juce::MathConstants<float>::halfPi * (1.f - (float) (N - 1 - i) / (float) fo)); k *= c * c; }
            oL[(size_t) i] *= k; oR[(size_t) i] *= k;
        }
    }
}
