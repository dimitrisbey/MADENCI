#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

#define TR(s) juce::String::fromUTF8 (s)

enum FxType { ReverseReverb = 0, Stutter = 1, Thick = 2, TapeStop = 3, Fan = 4, Delay = 5, Phone = 6, Harmony = 7, Wider = 8, Burn = 9, Vocoder = 10, NumFx = 11 };

struct ParamDef { const char* name; float mn, mx, def, step; const char* unit = nullptr; };
struct FxInfo   { const char* name; juce::uint32 colour; ParamDef p[3]; int n; double defLen, maxLen; };   // n: efektin kendi kontrol sayısı

inline const FxInfo& fxInfo (int t)
{
    static const FxInfo info[NumFx] = {
        { "Reverse Reverb", 0xffbf5af2, { { "Oda", 0.1f, 1.0f, 0.7f, 0.01f },        { "Seviye", 0.0f, 1.5f, 0.8f, 0.01f } }, 2, 0.6, 30.0 },   // maxLen 30 sn: bölge istenildiği kadar genişletilebilir (kaynak bölgenin tamamı swell olur)
        { "Stutter",        0xffff9f0a, { { "Tekrar", 1.f, 16.f, 4.f, 1.f, " ×" },   { "Seviye", 0.0f, 1.5f, 1.0f, 0.01f } }, 2, 0.35, 3.0 },
        { "Kalın Ses",      0xff30d158, { { "Pitch (st)", -12.f, 0.f, -5.f, 0.1f, " st" }, { "Seviye", 0.0f, 1.5f, 0.7f, 0.01f } }, 2, 1.0, 600.0 },
        // Tape Stop: "Bitiş" = tape'in geri açılma süresi (ms); efektin uzunluğu timeline'dan ayarlanır; Seviye p[2]'de
        { "Tape Stop",      0xffff375f, { { "Başlangıç", 0.f, 2000.f, 0.f, 1.f, " ms" }, { "Bitiş", 20.f, 1500.f, 250.f, 10.f, " ms" }, { "Seviye", 0.0f, 1.5f, 1.0f, 0.01f } }, 3, 0.9, 3.0 },
        // Fan: kendi kontrolü sadece Seviye; FAN (hız + derinlik) her efektte ortak
        { "Fan",            0xff5e5ce6, { { "Seviye", 0.0f, 1.5f, 1.0f, 0.01f } }, 1, 1.0, 600.0 },
        // Delay: nota aralığıyla (div) tekrar eden yankılar; Tekrar = yankı sayısı
        { "Delay",          0xff0a84ff, { { "Tekrar", 1.f, 8.f, 3.f, 1.f, " ×" }, { "Seviye", 0.0f, 1.5f, 0.7f, 0.01f } }, 2, 0.4, 3.0 },
        // Telefon: Mod knob'u ile Phone / Radio / Walkie-Talkie / Amplifier karakterleri (Effect::mode)
        { "Telefon",        0xffffd60a, { { "Seviye", 0.0f, 1.5f, 1.0f, 0.01f } }, 1, 1.0, 600.0 },
        // Harmony: Voices (1..8) / Width (%) / Seviye; Humanize ve Scale kendi knob'larında. Bölgenin kaynağından önceden render edilir (sadece armoni sesleri; lead kuru sesten gelir)
        { "Harmony",        0xffff6b9d, { { "Voices", 1.f, 8.f, 3.f, 1.f }, { "Width", 0.f, 100.f, 50.f, 1.f, "%" }, { "Seviye", 0.0f, 1.5f, 1.0f, 0.01f } }, 3, 1.5, 12.0 },
        // Wider: stereo genişletme (mono kaynakta ilişkisizleştirme). Burn: yüksek sıcaklıklı satürasyon, Mod knob'u BURN / BEAST. Vocoder: vokal modülatör, dahili taşıyıcı; Mod = ROBOT / CHORD / CHOIR / NOISE, Scale = taşıyıcı anahtarı (kaynaktan bulunan key'e kendiliğinden çekilir)
        { "Wider",        0xff64d2ff, { { "Genişlik", 0.f, 100.f, 60.f, 1.f, "%" }, { "Seviye", 0.0f, 1.5f, 1.0f, 0.01f } }, 2, 1.0, 600.0 },
        { "Burn",         0xffff3b1d, { { "Sıcaklık", 0.f, 100.f, 50.f, 1.f, "%" }, { "Seviye", 0.0f, 1.5f, 1.0f, 0.01f } }, 2, 1.0, 600.0 },
        { "Vocoder",      0xffc7f464, { { "Bant", 4.f, 32.f, 16.f, 1.f }, { "Seviye", 0.0f, 1.5f, 1.0f, 0.01f } }, 2, 2.0, 600.0 }
    };
    return info[juce::jlimit (0, (int) NumFx - 1, t)];
}

// Stutter hızı: nota değeri, çeyrek nota cinsinden (1/6, 1/12, 1/24 üçlemelerdir)
struct NoteDef { const char* name; double beats; };
constexpr int kNumNotes = 10, kNumBasicNotes = 8;   // Stutter / Delay ilk 8'ini kullanır, FAN hepsini (1/64, 1/128 dahil)
inline const NoteDef& noteDef (int i)
{
    static const NoteDef n[kNumNotes] = { { "1/2", 2.0 }, { "1/4", 1.0 }, { "1/6", 2.0 / 3 }, { "1/8", 0.5 },
                                          { "1/12", 1.0 / 3 }, { "1/16", 0.25 }, { "1/24", 1.0 / 6 }, { "1/32", 0.125 }, { "1/64", 0.0625 }, { "1/128", 0.03125 } };
    return n[juce::jlimit (0, kNumNotes - 1, i)];
}

constexpr int kPanN = 64;   // PANBOIII: efekt sesinin başından sonuna 64 noktalı pan eğrisi (-1 sol .. +1 sağ)
constexpr int kNumKnobs = 14;   // efekt kartındaki kontrol sayısı (PluginEditor FxCard::k): her birine otomasyon eğrisi yazılabilir, bkz. curveOf

struct Effect
{
    int id = 0, type = 0;
    double start = 0.0, length = 0.5;   // saniye, host timeline
    float p[3] = { 0.f, 0.f, 0.f };
    int div = 3;                        // Stutter: noteDef() indeksi
    bool muted = false;                 // susturulmuş efekt çalmaz, gri görünür
    bool fan = false;                   // FAN: efektin sesine kesik kesik tremolo (Fan tipinde hep açık)
    int fanDiv = 3;                     // FAN hızı: noteDef() indeksi
    float fanDepth = 1.f;               // 0 = etkisiz, 1 = tam kesik
    float panPos = 0.f;                 // sabit pan (-1 sol .. +1 sağ): Pan knob'u
    float lvl[kPanN] = {};              // seviye otomasyonu (hepsi 0 = değişiklik yok), bkz. lvlGain
    bool dark = false;                  // Delay: KARANLIK SES (yankılar alçak geçiren filtreden geçer)
    float pan[kPanN] = {};              // hepsi 0 = pan yok
    double fadeIn = 0.0, fadeOut = 0.0; // saniye: efektin sesi başında / sonunda kuru sese geçiş
    float fadeInC = 0.f, fadeOutC = 0.f; // fade eğrisi (-1 yavaş başlar .. 0 doğrusal .. +1 hemen duyulur), bkz. fadeShape
    float wet = 1.f;                    // DRY/WET (0 = sadece kuru, 1 = tam efekt)
    float wc[kPanN] = {};               // DRY/WET otomasyonu (0 = knob değeri, -1 = kuru, +1 = tam efekt), bkz. wetGain
    float ac[kNumKnobs][kPanN] = {};    // diğer kontrollerin otomasyonu (0 = knob değeri, -1 = alt sınır, +1 = üst sınır), bkz. curveOf / autoKnob
    bool pingPong = false;              // Delay: yankılar sırayla sol / sağdan gelir
    int mode = 0;                       // Burn: 0 burn, 1 beast. Vocoder: 0 robot, 1 chord, 2 choir, 3 noise. Reverse Reverb: 0 chamber, 1 hall, 2 room, 3 plate. Telefon: 0 phone, 1 radio, 2 walkie-talkie, 3 amplifier. Harmony: kullanılmaz
    float tail = 0.5f;                  // Reverse Reverb: kuyruk (0..1), bkz. revTailSec
    float rnd = 0.3f;                   // Harmony: Humanize (zamanlama + perde dalgası)
    int scale = 0;                      // Harmony / Vocoder: 0..11 majör (C..B), 12..23 minör
    bool scaleAuto = true;              // true: key kaynak sesten bulunur ve knob oraya çekilir (worker, detectKeys). Knob'a dokununca false
    float fanSmooth = 2.f;              // FAN geçiş süresi (ms): açık <-> kapalı yumuşatma
    float reverb = 0.f;                 // Stutter: tekrarlara reverb (0 = yok, 1 = tam)
    int parent = 0;                     // yalnızca motor listesinde (flattenFx): alt efektin ana efektinin id'si, 0 = ana efekt
    std::vector<Effect> subs;           // EKLE ile bu efektin üstüne eklenenler (Fan hariç: o 'fan' alanlarında). Konum / uzunluk ana efektten gelir, bkz. flattenFx
};

// Motorun gördüğü düz liste: her alt efekt, ana efektin konum / uzunluğuyla ayrı bir efekt olur (ana efekt susturulduysa alt efektler de)
inline std::vector<Effect> flattenFx (const std::vector<Effect>& v)
{
    std::vector<Effect> out;
    out.reserve (v.size());
    for (const auto& e : v)
    {
        out.push_back (e);
        out.back().subs.clear();
        for (auto s : e.subs)
        {
            s.start = e.start; s.length = e.length; s.muted = s.muted || e.muted; s.parent = e.id;
            s.fadeIn = juce::jlimit (0.0, s.length, s.fadeIn);
            s.fadeOut = juce::jlimit (0.0, s.length - s.fadeIn, s.fadeOut);
            s.subs.clear();
            out.push_back (std::move (s));
        }
    }
    return out;
}

// Fade kazancı: x 0..1 (0 = sessiz uç, 1 = tam). c > 0 eğriyi yukarı bükerek ilk duyulan kısmı öne çeker
inline float fadeShape (float x, float c) { return c == 0.f ? x : std::pow (x, std::pow (4.f, -c)); }

inline bool hasPan (const Effect& e) { for (float v : e.pan) if (v != 0.f) return true; return false; }
inline bool hasWet (const Effect& e) { for (float v : e.wc) if (v != 0.f) return true; return false; }
inline bool hasLvl (const Effect& e) { for (float v : e.lvl) if (v != 0.f) return true; return false; }

inline float getParam (const Effect& e, int i) { return e.p[i]; }
inline void setParam (Effect& e, int i, float v) { e.p[i] = v; }

inline const ParamDef kFanDepth { "Derinlik", 0.f, 1.f, 1.f, 0.01f };
inline const ParamDef kFanSmooth { "Yumuşat", 0.f, 300.f, 2.f, 1.f, " ms" };
inline const ParamDef kDryWet { "Dry/Wet", 0.f, 100.f, 100.f, 1.f, "%" };
inline const ParamDef kRevMode { "Mod", 0.f, 3.f, 0.f, 1.f };
inline const ParamDef kPingPong { "Ping Pong", 0.f, 1.f, 0.f, 1.f };
inline const ParamDef kReverb { "Reverb", 0.f, 100.f, 0.f, 1.f, "%" };
inline const ParamDef kDark { "Karanlık", 0.f, 1.f, 0.f, 1.f };
inline const ParamDef kTail { "Kuyruk", 0.f, 100.f, 50.f, 1.f, "%" };
inline const ParamDef kRandom { "Humanize", 0.f, 100.f, 30.f, 1.f, "%" };
inline const ParamDef kScale { "Scale", 0.f, 23.f, 0.f, 1.f };
inline const char* const kRevModeNames[4] = { "CHAMBER", "HALL", "ROOM", "PLATE" };
inline const char* const kPhoneModeNames[4] = { "PHONE", "RADIO", "WALKIE", "AMP" };
inline const char* const kBurnModeNames[2] = { "BURN", "BEAST" };
inline const char* const kVocoderModeNames[4] = { "ROBOT", "CHORD", "CHOIR", "NOISE" };
inline juce::String scaleName (int v)
{
    static const char* const n[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    v = juce::jlimit (0, 23, v);
    return juce::String (n[v % 12]) + (v >= 12 ? " min" : " maj");
}

// Reverse Reverb kuyruğu (sn): knob 0..1 -> 0.1 .. 6 sn (üstel), 0.5 ~ 0.77 sn
inline double revTailSec (float tn) { return 0.1 * std::pow (60.0, (double) juce::jlimit (0.f, 1.f, tn)); }
constexpr double kHarmonyTail = 0.15;   // Harmony: gecikmeli seslerin bölge sonundan sonraki kuyruğu (sn)
inline bool isPrepType (int t) { return t == ReverseReverb || t == Stutter || t == Harmony; }   // kaynaktan önceden render edilen efektler

// FAN kazancı: cycles = döngü sayısı (1 döngü = bir nota süresi). Yarım döngü açık, yarısı kapalı; geçişler 'edge' (döngü oranı, en çok 0.5) kadar sürer:
// ph 0..edge yükselir, 0.5..0.5+edge alçalır. Açık alan hep 0.5 döngü. Mod::apply ile aynı şekil.
inline float fanGain (double cycles, float depth, double edge)
{
    const double ph = cycles - std::floor (cycles), e = juce::jmax (1e-9, edge);
    const double open = ph < 0.5 ? juce::jmin (1.0, ph / e) : juce::jmax (0.0, 1.0 - (ph - 0.5) / e);
    return 1.f - depth * (1.f - (float) open);
}

// FAN otomatik kazanç: kapalı yarım döngü ortalama seviyeyi düşürür; RMS'i koruyacak çarpan (derinlik 1'de ~+3 dB)
inline float fanAutoGain (float depth, double edge)
{
    const double d = depth, ms = (1.0 - d) * (1.0 - d) + (1.0 - d) * d + d * d * (0.5 - edge / 3.0);
    return (float) (1.0 / std::sqrt (juce::jmax (0.05, ms)));
}

inline float curveAt (const float* c, double x)   // 64 noktalı eğri, doğrusal ara değer. x: 0..1
{
    const double f = juce::jlimit (0.0, 1.0, x) * (kPanN - 1);
    const int i = juce::jmin (kPanN - 2, (int) f);
    return juce::jlimit (-1.f, 1.f, c[i] + (c[i + 1] - c[i]) * (float) (f - i));
}
// Seviye eğrisi: 0 = ayarlı seviye, -1 = sessiz, +1 = x1.5
// DRY/WET eğrisi: 0 = knob değeri, -1 = tam kuru, +1 = tam efekt
inline float wetGain (const float* c, float base, double x)
{
    const float v = curveAt (c, x);
    return v < 0.f ? base * (1.f + v) : base + (1.f - base) * v;
}
inline float lvlGain (const float* c, double x) { const float v = curveAt (c, x); return v < 0.f ? 1.f + v : 1.f + 0.5f * v; }

// Kontrol (knob) indeksine göre otomasyon eğrisi. İndeks = FxCard::k: 0..2 efektin kendi kontrolleri (sonuncusu Seviye), 3 FAN derinliği, 4 Pan, 5 Reverb modu,
// 6 Dry/Wet, 7 Ping Pong, 8 FAN yumuşatma, 9 Stutter reverb, 10 Karanlık. Pan / Seviye / Dry-Wet eski alanlarında durur (eski projeler bozulmasın), gerisi ac'de.
inline const float* curveOf (const Effect& e, int ki)
{
    if (ki == 4) return e.pan;
    if (ki == 6) return e.wc;
    if (ki < 3 && ki == fxInfo (e.type).n - 1) return e.lvl;
    return e.ac[ki];
}
inline float* curveOf (Effect& e, int ki) { return const_cast<float*> (curveOf (static_cast<const Effect&> (e), ki)); }
inline bool hasCurve (const Effect& e, int ki) { const float* c = curveOf (e, ki); for (int i = 0; i < kPanN; ++i) if (c[i] != 0.f) return true; return false; }
inline bool hasAc (const Effect& e) { for (const auto& c : e.ac) for (float v : c) if (v != 0.f) return true; return false; }

// Otomasyonlu değer: eğri 0 = knob değeri, -1 = alt sınır, +1 = üst sınır
inline float autoVal (const float* c, float base, float mn, float mx, double x)
{
    const float v = curveAt (c, x);
    return v < 0.f ? base + (base - mn) * v : base + (mx - base) * v;
}
struct KnobRange { float base, mn, mx; };   // knob değeri ve sınırları (motor birimi: Reverb 0..1)
inline KnobRange knobRange (const Effect& e, int ki)
{
    switch (ki)
    {
        case 3:  return { e.fanDepth, 0.f, 1.f };
        case 5:  return { (float) e.mode, 0.f, e.type == Harmony || e.type == Burn ? 1.f : 3.f };
        case 7:  return { e.pingPong ? 1.f : 0.f, 0.f, 1.f };
        case 8:  return { e.fanSmooth, 0.f, 300.f };
        case 9:  return { e.reverb, 0.f, 1.f };
        case 10: return { e.dark ? 1.f : 0.f, 0.f, 1.f };
        case 11: return { e.tail, 0.f, 1.f };
        case 12: return { e.rnd, 0.f, 1.f };
        case 13: return { (float) e.scale, 0.f, 23.f };
        default: { const int i = juce::jlimit (0, 2, ki); const auto& d = fxInfo (e.type).p[i]; return { e.p[i], d.mn, d.mx }; }
    }
}
inline float autoKnob (const Effect& e, int ki, double x)   // x: 0..1 (otomasyon penceresi boyunca), Pan / Dry-Wet / Seviye hariç kontroller
{
    const auto r = knobRange (e, ki);
    return autoVal (curveOf (e, ki), r.base, r.mn, r.mx, x);
}
inline float autoKnobMax (const Effect& e, int ki)   // eğrinin ulaştığı en yüksek değer
{
    const auto r = knobRange (e, ki);
    const float v = *std::max_element (curveOf (e, ki), curveOf (e, ki) + kPanN);
    return v > 0.f ? r.base + (r.mx - r.base) * v : r.base;
}

// Sabit güçlü pan, orta = 1.0. x: 0..1 (efekt sesi boyunca), off: Pan knob'unun sabit kayması
inline void panGains (const float* pn, double x, float off, float& gl, float& gr)
{
    const float v = juce::jlimit (-1.f, 1.f, curveAt (pn, x) + off);
    const float th = (v + 1.f) * juce::MathConstants<float>::pi * 0.25f;
    gl = juce::MathConstants<float>::sqrt2 * std::cos (th);
    gr = juce::MathConstants<float>::sqrt2 * std::sin (th);
}

inline double effBpm (double host) { return host >= 20.0 ? host : 120.0; }   // host BPM vermiyorsa 120

// Stutter: tek tekrarın süresi, tekrar sayısı (toplam ön süre 8 sn'yi geçmez)
inline double stutterSlice (int div, double bpm) { return 60.0 / bpm * noteDef (div).beats; }
// Eklenti sabit kLookSec gecikme (PDC) bildirir: host sesi bu kadar ÖNDEN verir, swell / stutter ileriye bakılarak canlı üretilir (tarama yok).
// Tekrar sayısı: tekrarlar + kaynak dilimi + güvenlik payı bu süreye sığmalı.
constexpr double kLookSec = 3.0, kLookMargin = 0.15;
inline int stutterReps (const Effect& e, double bpm)   // tekrarlar vokalden ÖNCE çalınıp önceden render edilir: değer eğrinin başlangıcından okunur
{
    const double sl = stutterSlice (e.div, bpm), n = juce::jmin (e.length, sl);
    (void) n;
    return juce::jlimit (1, juce::jmax (1, (int) (8.0 / sl)), juce::roundToInt (autoKnob (e, 0, 0.0)));
}

// Delay: yankı sayısı (son yankı en çok 7 sn geride: giriş geçmişi halka tamponu 8 sn)
inline int delayRepsAt (const Effect& e, double bpm, double x)   // x: 0..1, otomasyonlu yankı sayısı
{
    return juce::jlimit (1, juce::jmax (1, (int) (7.0 / stutterSlice (e.div, bpm))), juce::roundToInt (autoKnob (e, 0, x)));
}
inline int delayReps (const Effect& e, double bpm)   // en çok yankı sayısı (otomasyon varsa eğrinin tepesi): aktif aralık / çizim bununla
{
    return juce::jlimit (1, juce::jmax (1, (int) (7.0 / stutterSlice (e.div, bpm))), juce::roundToInt (autoKnobMax (e, 0)));
}

// Efektin dayandığı kaynak ses aralığı (saniye cinsinden uzunluk): bu aralık duyulmuş (önbellekte) olmalı
inline double srcSeconds (const Effect& e, double bpm)
{
    if (e.type == ReverseReverb) return juce::jmin (e.length, 30.0);
    if (e.type == Stutter) return juce::jmin (e.length, stutterSlice (e.div, bpm));
    if (e.type == Harmony) return juce::jmin (e.length, 12.0);
    return 0.0;
}
// Efektin başlangıcından ÖNCE çalan süre (swell / stutter tekrarları)
inline double leadSeconds (const Effect& e, double bpm)
{
    if (e.type == ReverseReverb) return revTailSec (autoKnob (e, 11, 0.0));   // swell kuyruğu: render sırasında eğri izlenemez, başlangıç değeri
    if (e.type == Stutter) return stutterReps (e, bpm) * stutterSlice (e.div, bpm);
    return 0.0;
}

// Otomasyon eğrilerinin (Pan / Seviye / Dry-Wet / kontroller) yayıldığı aralık (saniye); motorun Mod::make çağrılarıyla aynı. start / length: ana efektinki (alt efektler onu kullanır)
inline void modWindow (const Effect& e, double start, double length, double bpm, double& a, double& b)
{
    a = start; b = start + length;
    if (e.type == ReverseReverb) { a = start - leadSeconds (e, bpm); b = start + juce::jmin (length, 30.0); }
    else if (e.type == Harmony) { a = start; b = start + juce::jmin (length, 12.0) + kHarmonyTail; }
    else if (e.type == Stutter) { a = start - leadSeconds (e, bpm); b = start + (autoKnob (e, 9, 0.0) > 0.f ? 1.5 : 0.0); }
    else if (e.type == TapeStop) a = juce::jmin (b - 0.02, start + (double) autoKnob (e, 0, 0.0) * 0.001);
    else if (e.type == Delay) { const double d = stutterSlice (e.div, bpm); a = start + d; b = start + length + d * delayReps (e, bpm); }
}

// Alt efekt (EKLE) kuru sese değil, ana efektin ürettiği sese uygulanır: penceresi ana efektinkinden zincirlenir (Delay yankı kuyruğu dahil).
// Reverse Reverb / Stutter alt efektleri kaynak kaydından hazırlandığı için kendi penceresini kullanır. Motorun (örnek cinsinden) zincirleriyle aynı.
inline void modWindowSub (const Effect& par, int si, double bpm, double& a, double& b)
{
    modWindow (par, par.start, par.length, bpm, a, b);
    for (int j = 0; j <= si && j < (int) par.subs.size(); ++j)
    {
        const auto& s = par.subs[(size_t) j];
        if (isPrepType (s.type)) { if (j == si) modWindow (s, par.start, par.length, bpm, a, b); continue; }
        if (s.muted) continue;
        double sa = a, sb = b;
        if (s.type == Delay) { const double d = stutterSlice (s.div, bpm); sa = a + d; sb = b + d * delayReps (s, bpm); }
        else if (s.type == TapeStop) sa = juce::jmin (b - 0.02, a + (double) autoKnob (s, 0, 0.0) * 0.001);
        if (j == si) { a = sa; b = sb; return; }
        a = juce::jmin (a, sa); b = juce::jmax (b, sb);
    }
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
    std::atomic<int> colourMode { 0 };      // DAW track renkleri: 0 kapalı, 1 tam, 2 kısmi (sadece sol başlık)
    std::atomic<bool> gpu { true };         // OpenGL (GPU) çizim; kapalı ya da başlatılamazsa yazılım (CPU) çizimi
    std::atomic<bool> perf { false };       // FPS / çizim süresi sayacı
    static Settings& get() { static Settings s; return s; }
    void save() const
    {
        cacheDir().createDirectory();
        cacheDir().getChildFile ("settings.txt").replaceWithText ("auto2=" + juce::String (autoPrime ? 1 : 0) + "\nsync=" + juce::String (syncMs.load())
                                                                  + "\ncolor=" + juce::String (colourMode.load())
                                                                  + "\ngpu=" + juce::String (gpu ? 1 : 0) + "\nperf=" + juce::String (perf ? 1 : 0) + "\n");
    }
private:
    Settings()
    {
        for (auto& l : juce::StringArray::fromLines (cacheDir().getChildFile ("settings.txt").loadFileAsString()))
        {
            const auto k = l.upToFirstOccurrenceOf ("=", false, false), v = l.fromFirstOccurrenceOf ("=", false, false);
            
            if (k == "auto2") autoPrime = v.getIntValue() != 0;   // eski "auto" anahtarı hiç okunmuyordu; yeni anahtar + varsayılan açık
            if (k == "sync") syncMs = juce::jlimit (0.0, 1000.0, v.getDoubleValue());
            if (k == "color") colourMode = juce::jlimit (0, 2, v.getIntValue());
            if (k == "gpu") gpu = v.getIntValue() != 0;
            if (k == "perf") perf = v.getIntValue() != 0;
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
    e.id = nextEffectId(); e.type = type; e.start = start;
    for (int i = 0; i < 3; ++i) e.p[i] = fi.p[i].def;
    e.length = fi.defLen;
    e.fan = type == Fan;
    if (type == Delay) e.div = 1;
    return e;
}

struct TrackState;
// Undo/Redo kaydı kancası (History.h kurar): setEffects çağrılarında (önce, sonra) anlık görüntüsünü bildirir
using FxRecordFn = void (*) (TrackState&, const std::shared_ptr<const std::vector<Effect>>&, const std::shared_ptr<const std::vector<Effect>>&);
inline FxRecordFn gFxRecord = nullptr;

// Bir vokal track'inin (= plugin instance'ının) paylaşılan durumu. UI ve audio thread bunu kullanır.
struct TrackState : std::enable_shared_from_this<TrackState>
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
    ~TrackState() { for (int i = 0; i < kChunks; ++i) delete audio[(size_t) i].exchange (nullptr); for (auto& s : spare) delete s.exchange (nullptr); }

    // Audio thread (rt) asla new / delete yapmaz: worker'ın önceden hazırladığı yedek parçayı takar, yedeği tüketince worker'ı uyandırır.
    // Yedek de yoksa (worker yetişemedi) o örnekler yakalanmaz; sayfa 'dolu' sayılmaz, bir sonraki çalışta yazılır.
    std::atomic<Chunk*> spare[2] {};
    Chunk* takeSpare()
    {
        for (auto& s : spare) if (auto* c = s.exchange (nullptr)) { if (auto* w = wake.load()) w->notify(); return c; }
        return nullptr;
    }
    void fillSpares()   // worker
    {
        for (auto& s : spare) if (s.load() == nullptr) { auto* n = new Chunk(); Chunk* z = nullptr; if (! s.compare_exchange_strong (z, n)) delete n; }
    }
    Chunk* chunk (juce::int64 ci, bool create, bool rt = false)
    {
        if (ci < 0 || ci >= kChunks) return nullptr;
        auto* c = audio[(size_t) ci].load (std::memory_order_acquire);
        if (c != nullptr || ! create) return c;
        auto* n = rt ? takeSpare() : new Chunk();
        if (n == nullptr) return nullptr;
        if (audio[(size_t) ci].compare_exchange_strong (c, n, std::memory_order_acq_rel)) return n;
        if (! rt) { delete n; return c; }
        for (auto& s : spare) { Chunk* z = nullptr; if (s.compare_exchange_strong (z, n)) return c; }   // yarışı worker kazandı: yedek geri
        delete n;   // shortcut: worker aynı anda yedeği de yenilediyse (nanosaniyelik pencere) audio thread'de bir kez free; yedek sayısını artırarak kaldırılır
        return c;
    }
    void putAudio (juce::int64 pos, float x)   // audio thread
    {
        if (auto* c = chunk (pos >> kChunkBits, true, true))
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
    std::atomic<int> rescanTick { 0 };   // tarama bitti: hazırlıklar taze kaynaktan yeniden üretilsin (arayüz artırır, worker okur)
    std::atomic<double> hostBpm { 0.0 };              // 0 = host vermiyor (son bilinen değer projede saklanır)

    // Editör kapanıp açılınca / proje yeniden açılınca kaybolmasın diye editörün değil track'in durumu (sadece message thread)
    struct Ui { double viewStart = 0.0, pps = 80.0; int selId = -1; std::weak_ptr<TrackState> selTrack; } ui;

    juce::String name;
    std::atomic<juce::uint32> hostColour { 0 };   // DAW'daki track rengi (ARGB); 0 = host bildirmedi
    std::atomic<int> order { 0 };           // listedeki sıra (küçük = üstte), proje durumunda saklanır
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

    std::atomic<juce::Thread*> wake { nullptr };   // sahibi olan processor'ın worker'ı: efekt değişince uyandırılır
    std::atomic<bool> alive { true }, playing { false };
    std::atomic<juce::uint32> blockMs { 0 };   // son process çağrısı: host durunca process çağırmayabilir
    std::atomic<juce::uint32> stopMs { 0 };    // host DURMUŞKEN konum bildiren son process çağrısı: yoksa host'un Locate'i uyguladığını doğrulayamayız
    std::atomic<double> playTime { 0.0 };      // son bloğun başlangıç konumu (sn); host durmuşken de güncellenir (DAW'da elle taşınan konum plugin'e yansır)
    std::atomic<double> playWall { 0.0 };      // o bloğun işlendiği duvar saati (sn, hi-res)
    bool isPlaying() const { return playing.load() && juce::Time::getMillisecondCounter() - blockMs.load() < 300; }

    std::unique_ptr<std::atomic<float>[]> peaks;
    std::unique_ptr<std::atomic<Chunk*>[]> audio;

    std::shared_ptr<const std::vector<Effect>> getEffects()
    {
        const juce::SpinLock::ScopedLockType l (lock);
        return effects;
    }
    void setEffects (std::vector<Effect> v)   // kullanıcı düzenlemesi: Undo/Redo geçmişine yazılır
    {
        std::shared_ptr<const std::vector<Effect>> p = std::make_shared<std::vector<Effect>> (std::move (v));
        const auto old = setEffectsPtr (p);
        if (gFxRecord != nullptr) gFxRecord (*this, old, p);
    }
    std::shared_ptr<const std::vector<Effect>> getFlat()   // motor (audio / worker) için: alt efektler ayrı efekt olarak açılmış liste
    {
        const juce::SpinLock::ScopedLockType l (lock);
        return flat;
    }
    void setEffectsSilent (std::vector<Effect> v) { setEffectsPtr (std::make_shared<std::vector<Effect>> (std::move (v))); }   // proje yükleme: geçmişe yazılmaz
    std::shared_ptr<const std::vector<Effect>> setEffectsPtr (std::shared_ptr<const std::vector<Effect>> p)   // undo / redo: geçmişe yazılmaz. Önceki listeyi döndürür
    {
        std::shared_ptr<const std::vector<Effect>> old, f = p;
        if (std::any_of (p->begin(), p->end(), [] (const Effect& e) { return ! e.subs.empty(); })) f = std::make_shared<std::vector<Effect>> (flattenFx (*p));
        { const juce::SpinLock::ScopedLockType l (lock); old = std::move (effects); effects = std::move (p); flat = std::move (f); }
        if (auto* w = wake.load()) w->notify();
        return old;
    }
    bool tryGetFlat (std::shared_ptr<const std::vector<Effect>>& out)   // audio thread
    {
        const juce::SpinLock::ScopedTryLockType l (lock);
        if (! l.isLocked()) return false;
        out = flat;
        return true;
    }

private:
    juce::SpinLock lock;
    std::shared_ptr<const std::vector<Effect>> effects = std::make_shared<std::vector<Effect>>(), flat = effects;
};

// Tek efekti değiştirir; konum / uzunluk sınırlarını korur (arayüzün her yerinden ortak)
inline void editEffect (const std::shared_ptr<TrackState>& t, int id, const std::function<void (Effect&)>& fn)
{
    auto v = *t->getEffects();
    for (auto& e : v)
        if (e.id == id)
        {
            fn (e);
            e.start = juce::jmax (0.0, e.start);
            e.length = juce::jlimit (0.05, fxInfo (e.type).maxLen, e.length);
            e.fadeIn = juce::jlimit (0.0, e.length, e.fadeIn);
            e.fadeOut = juce::jlimit (0.0, e.length - e.fadeIn, e.fadeOut);
            break;
        }
    t->setEffects (std::move (v));
}

// Aynı process'teki tüm MADENCI instance'ları. shortcut: sadece aynı process, host plugin'leri ayrı process'e izole ederse çalışmaz.
class Registry
{
public:
    static Registry& get() { static Registry r; return r; }

    void add (const std::shared_ptr<TrackState>& t, const juce::String& nm = {})
    {
        const juce::ScopedLock l (cs);
        t->name = nm.isEmpty() ? "Vokal " + juce::String (++counter) : nm;
        t->order = ++seq;
        tracks.push_back (t);
    }
    std::vector<std::shared_ptr<TrackState>> list (bool includeHidden = false)
    {
        const juce::ScopedLock l (cs);
        return sorted (includeHidden);
    }
    // Görünür track'lerin yeni sırası; gizliler olduğu yerde kalır
    void reorder (const std::vector<std::shared_ptr<TrackState>>& visible)
    {
        const juce::ScopedLock l (cs);
        auto all = sorted (true);
        size_t k = 0;
        for (auto& t : all)
            if (! t->hidden && k < visible.size()) t = visible[k++];
        int n = 0;
        for (auto& t : all) t->order = ++n;
        seq = juce::jmax (seq, n);
    }
    void setOrder (TrackState& t, int v)   // proje açılırken kayıtlı sıra
    {
        const juce::ScopedLock l (cs);
        t.order = v;
        seq = juce::jmax (seq, v);
    }

private:
    juce::CriticalSection cs;
    std::vector<std::weak_ptr<TrackState>> tracks;
    int counter = 0, seq = 0;

    std::vector<std::shared_ptr<TrackState>> sorted (bool includeHidden)   // cs altında
    {
        std::vector<std::shared_ptr<TrackState>> out;
        for (auto it = tracks.begin(); it != tracks.end();)
        {
            auto s = it->lock();
            if (s == nullptr || ! s->alive) { it = tracks.erase (it); continue; }
            if (includeHidden || ! s->hidden) out.push_back (s);
            ++it;
        }
        std::stable_sort (out.begin(), out.end(), [] (const auto& a, const auto& b) { return a->order.load() < b->order.load(); });
        return out;
    }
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

    // Sadece ÇIKIŞ portu açılır (giriş yok): kendi mesajımızı geri duymayız, DAW'dan plugin'e konum ise playhead'den okunur, MIDI ile değil.
    bool locate (double sec)
    {
        const juce::ScopedLock l (cs);
        if (out == nullptr) return false;
        sec = juce::jmax (0.0, sec);
        const auto q = (juce::int64) (sec * 3000.0), now = (juce::int64) juce::Time::getMillisecondCounter();   // MMC çözünürlüğü: 1/30 sn * 1/100
        if (q == lastQ && now - lastLocateMs < 50) return true;   // aynı konuma çift tetik (tuş + tık, JUCE + host kancası) tek Locate olur
        lastQ = q; lastLocateMs = now;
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
    juce::int64 lastQ = -1, lastLocateMs = 0;
};
