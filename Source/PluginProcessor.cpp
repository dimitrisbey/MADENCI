#include <limits>
#include <algorithm>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "History.h"
#include "Harmony.h"

static constexpr int kMagic = 0x3243444d;   // "MDC2" (5 ms dilimli waveform + sayfa bayraklı kaynak ses)
static constexpr int kPages = TrackState::kChunk >> TrackState::kPageBits;
static juce::File cacheFile (const juce::String& id) { return cacheDir().getChildFile (id + ".mdc"); }

// Peaks + kaynak ses -> disk. Sadece çalma durunca / kapanırken çağrılır.
static void saveCache (TrackState& t)
{
    const auto f = cacheFile (t.trackId);
    f.getParentDirectory().createDirectory();
    t.dirty = false;
    std::vector<std::pair<int, TrackState::Chunk*>> chunks;
    for (int i = 0; i < TrackState::kChunks; ++i)
        if (auto* c = t.chunk (i, false)) chunks.emplace_back (i, c);
    std::vector<float> pk ((size_t) TrackState::kBuckets);
    for (size_t i = 0; i < pk.size(); ++i) pk[i] = t.peaks[i].load (std::memory_order_relaxed);

    juce::TemporaryFile tmp (f);
    {
        juce::FileOutputStream o (tmp.getFile());
        if (o.failedToOpen()) { t.dirty = true; return; }
        o.writeInt (kMagic);
        o.writeDouble (t.audioSr);
        o.write (pk.data(), pk.size() * sizeof (float));
        o.writeInt ((int) chunks.size());
        std::uint8_t fl[kPages];
        for (auto& c : chunks)
        {
            for (int i = 0; i < kPages; ++i) fl[i] = c.second->full[i].load (std::memory_order_relaxed);
            o.writeInt (c.first);
            o.write (c.second->d, sizeof (c.second->d));
            o.write (fl, sizeof (fl));
        }
    }
    if (! tmp.overwriteTargetFileWithTemporary()) t.dirty = true;
}

// Sadece henüz duyulmamış yerleri doldurur (bellekteki taze veri disktekinden önceliklidir).
static void loadCache (TrackState& t, const juce::String& id)
{
    const auto f = cacheFile (id);
    juce::FileInputStream in (f);
    if (in.failedToOpen() || in.readInt() != kMagic) return;
    const double fsr = in.readDouble();
    std::vector<float> pk ((size_t) TrackState::kBuckets);
    const int pkBytes = (int) (pk.size() * sizeof (float));
    if (in.read (pk.data(), pkBytes) != pkBytes) return;
    for (size_t i = 0; i < pk.size(); ++i)
        if (t.peaks[i].load() < 0.f) t.peaks[i].store (pk[i]);

    if (t.audioSr == 0.0 || t.audioSr == fsr)   // farklı sample rate'in sesi kullanılmaz, waveform yine de kalır (dilimler zaman bazlı)
    {
        t.audioSr = fsr;
        const int count = in.readInt();
        auto c = std::make_unique<TrackState::Chunk>();
        std::uint8_t fl[kPages];
        for (int k = 0; k < count; ++k)
        {
            const int ci = in.readInt();
            if (in.read (c->d, (int) sizeof (c->d)) != (int) sizeof (c->d) || in.read (fl, (int) sizeof (fl)) != (int) sizeof (fl)) break;
            if (ci < 0 || ci >= TrackState::kChunks) continue;
            auto* dst = t.chunk (ci, true);
            bool any = false;
            for (int i = 0; i < kPages && ! any; ++i) any = dst->full[i].load() != 0;
            if (any) continue;   // bellekte gerçekten duyulmuş veri var: taze veri öncelikli
            std::memcpy (dst->d, c->d, sizeof (dst->d));
            for (int i = 0; i < kPages; ++i) dst->full[i].store (fl[i]);
        }
    }

    f.setLastModificationTime (juce::Time::getCurrentTime());   // eski önbellekleri temizle (120 gün dokunulmayan)
    for (auto& o : cacheDir().findChildFiles (juce::File::findFiles, false, "*.mdc"))
        if (o.getLastModificationTime() < juce::Time::getCurrentTime() - juce::RelativeTime::days (120)) o.deleteFile();
}

static constexpr int kEraseRun = 10;       // üst üste bu kadar (5 ms'lik) sessiz dilim = waveform gerçekten silinir (50 ms)
static constexpr float kSilence = 0.002f;   // bunun altı "ses yok": waveform'a yazılmaz, çizilmez

MadenciProcessor::BusesProperties MadenciProcessor::makeBuses()
{
    auto b = BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                                    .withOutput ("Output", juce::AudioChannelSet::stereo(), true);
    for (int i = 0; i < kAux; ++i) b = b.withInput ("Vokal " + juce::String (i + 1), juce::AudioChannelSet::stereo(), false);
    return b;
}

MadenciProcessor::MadenciProcessor()
    : AudioProcessor (makeBuses()), state (std::make_shared<TrackState>())
{
    Registry::get().add (state);
    FxHistory::get();   // kayıt kancasını kur (düzenlemeler editör açılmadan da güvenle kaydedilir)
    for (int i = 0; i <= kAux; ++i)
    {
        lanes[i] = std::make_unique<Lane>();
        auto& L = *lanes[i];
        L.plays.reserve (256);
        L.live.reserve (256);
        L.grp.reserve (256);
        L.fxRetired.reserve (16); L.idxRetired.reserve (16);
        L.cand.reserve (kFxIdxCap);
        if (i == 0) { L.state = state; L.active = true; }
        else
        {
            L.state = std::make_shared<TrackState>();
            L.state->parent = state;
            L.state->hidden = true;   // bus girişi bağlanınca görünür
            Registry::get().add (L.state, "Kanal " + juce::String (i));
        }
        L.fx = L.state->getFlat();
    }
    for (auto& L : lanes) L->state->wake = &worker;
    worker.startThread();
}

MadenciProcessor::~MadenciProcessor()
{
    for (auto& L : lanes) { L->state->wake = nullptr; L->state->alive = false; }
    worker.stopThread (3000);
    for (auto& L : lanes) if (L->state->dirty.load()) saveCache (*L->state);
}

bool MadenciProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto o = l.getMainOutputChannelSet();
    if (! ((o == juce::AudioChannelSet::stereo() || o == juce::AudioChannelSet::mono()) && o == l.getMainInputChannelSet())) return false;
    for (int i = 1; i <= kAux; ++i)
    {
        const auto c = l.getChannelSet (true, i);
        if (! (c.isDisabled() || c == juce::AudioChannelSet::mono() || c == juce::AudioChannelSet::stereo())) return false;
    }
    return true;
}

void MadenciProcessor::prepareToPlay (double sampleRate, int)
{
    {
        const juce::ScopedLock l (workLock);
        sr = sampleRate;
        srI = juce::jmax<juce::int64> (1, std::llround (sr));
        for (auto& L : lanes) L->state->setAudioRate (sr);
    }
    clickLen = (int) (0.006 * sr);
    Ld = 0;   // gecikme yok: Play'e basınca ses hemen gelir. Swell / stutter kaynağı önbellekten (duyulmuş ses) okunur
    setLatencySamples (0);
    hasExpected = false;
    ringsReady = false;   // Controller Mode: master instance ring / DSP buffer ayırmaz
    if (! isMaster.load()) allocDsp();
    worker.notify();   // sr değişti: anahtarlar (örnek konumları) yeniden hesaplanır
}

// Ring + DSP buffer'ları ayırır (master değilken: prepareToPlay, ya da master'dan çıkınca worker). Bitince audio thread tam işlemeye geçer.
void MadenciProcessor::allocDsp()
{
    const juce::ScopedLock wl (workLock);
    for (auto& L : lanes) { for (auto& p : L->ps) p.buf.assign (16384, 0.f); for (auto& p : L->sps) p.buf.assign (16384, 0.f); }
    const int rs = juce::nextPowerOfTwo ((int) ((kLookSec + 8.5) * sr));   // Tape Stop en çok 1.5 sn, Delay en çok 7 sn geriden okur, swell / stutter kaynağı kLookSec ileride
    {
        const juce::ScopedLock l (workLock);   // worker ring'i okurken yeniden ayrılmasın
        for (int i = 0; i <= kAux; ++i)
        {
            for (auto& r : lanes[i]->ring) { r.assign (i == 0 || getChannelCountOfBus (true, i) > 0 ? (size_t) rs : 0, 0.f); lanes[i]->ringMask = rs - 1; }
            for (auto& r : lanes[i]->sring) r.assign (i == 0 || getChannelCountOfBus (true, i) > 0 ? (size_t) rs : 0, 0.f);
            lanes[i]->head = -1; lanes[i]->runStartA = 0;
        }
    }
    for (auto& L : lanes)
        for (int c = 0; c < 2; ++c)
        {
            L->phn[c].prepare (sr); L->sphn[c].prepare (sr);
            for (auto& X : L->xfx) { X.brn[c].prepare (sr); X.wid.prepare (sr); X.voc.prepare (sr); }
            L->dk1[c].set (false, 800.0, sr); L->dk2[c].set (false, 800.0, sr); L->sdk1[c].set (false, 800.0, sr); L->sdk2[c].set (false, 800.0, sr);
        }
    resetDsp();
    ringsReady.store (true, std::memory_order_release);
}

void MadenciProcessor::resetDsp()
{
    for (auto& L : lanes)
    {
        for (auto& p : L->ps) p.reset();
        for (auto& p : L->sps) p.reset();
        L->thickId = L->sthickId = -1;
        for (int c = 0; c < 2; ++c) { L->phn[c].reset(); L->dk1[c].reset(); L->dk2[c].reset(); L->sphn[c].reset(); L->sdk1[c].reset(); L->sdk2[c].reset(); }
        L->phoneOn = L->darkOn = L->sphoneOn = L->sdarkOn = false;
        for (auto& X : L->xfx) X.on[0] = X.on[1] = X.on[2] = false;
    }
}

MadenciProcessor::Key MadenciProcessor::keyOf (const Effect& e, double bpm) const
{
    Key k;
    k.type = e.type;
    k.s = (juce::int64) std::llround (e.start * sr);
    k.n = (juce::int64) std::llround (srcSeconds (e, bpm) * sr);
    // Önceden render edilen değerler (Oda, Mod, Tekrar, Reverb) otomasyon eğrisinin başlangıcındaki değerle üretilir: render sırasında eğri izlenemez
    if (e.type == ReverseReverb) { k.a = autoKnob (e, 0, 0.0); k.div = juce::jlimit (0, 3, juce::roundToInt (autoKnob (e, 5, 0.0))); k.rv = juce::jlimit (0.f, 1.f, autoKnob (e, 11, 0.0)); }   // div: reverb modu, rv: kuyruk
    else if (e.type == Harmony)   // a: ses sayısı, div: scale, rv: width, b: humanize
    {
        k.a = (float) juce::jlimit (1, 8, juce::roundToInt (autoKnob (e, 0, 0.0)));
        k.div = juce::jlimit (0, 23, juce::roundToInt (autoKnob (e, 13, 0.0)));
        k.rv = juce::jlimit (0.f, 1.f, autoKnob (e, 1, 0.0) * 0.01f); k.b = juce::jlimit (0.f, 1.f, autoKnob (e, 12, 0.0));
    }
    else { k.a = (float) stutterReps (e, bpm); k.div = e.div; k.bpm = bpm; k.rv = autoKnob (e, 9, 0.0); }
    return k;
}

MadenciProcessor::LiveSpan MadenciProcessor::liveSpan (const Effect& e, bool sub, juce::int64 ca, juce::int64 cb, double bpm) const
{
    LiveSpan s;
    s.b = sub ? cb : (juce::int64) std::llround ((e.start + e.length) * sr);
    s.a = sub ? ca : (juce::int64) std::llround (e.start * sr);
    if (e.type == TapeStop) s.a = juce::jmin (s.b - (juce::int64) (0.02 * sr), sub ? ca + (juce::int64) std::llround (autoKnob (e, 0, 0.0) * 0.001 * sr) : (juce::int64) std::llround ((e.start + autoKnob (e, 0, 0.0) * 0.001) * sr));   // yavaşlama bölgenin başından p[0] ms sonra başlar (eğrinin başlangıç değeri)
    if (e.type == Delay)   // aktif aralık: ilk yankının başından son yankının bitişine
    {
        s.dd = juce::jmax<juce::int64> (1, (juce::int64) std::llround (stutterSlice (e.div, bpm) * sr));
        s.rr = delayReps (e, bpm); s.sa = s.a; s.sn = s.b - s.a;
        s.a += s.dd; s.b += s.dd * s.rr;
    }
    return s;
}

// Zaman indeksi (worker'da kurulur): processBlock'taki tarama ile aynı ca / cb zincirini kurar, ama kapasite / mute gibi bloğa bağlı kısıtları yok sayar (aralık geniş olur, asla dar olmaz).
std::shared_ptr<const MadenciProcessor::FxIndex> MadenciProcessor::buildFxIndex (const std::shared_ptr<const std::vector<Effect>>& fx, double bpm)
{
    auto ix = std::make_shared<FxIndex>();
    ix->fx = fx; ix->bpm = bpm; ix->sr = sr;
    auto& g = ix->g;
    const auto& v = *fx;
    juce::int64 ca = 0, cb = 0;
    for (size_t fi = 0; fi < v.size(); ++fi)
    {
        const auto& e = v[fi];
        const bool sub = e.parent != 0;
        if (! sub || g.empty())
        {
            if (g.size() >= kFxIdxCap) return ix;   // sığmadı: ok = false, audio thread tam tarama yapar (cand kapasitesi sabit)
            g.push_back ({ fi, fi, std::numeric_limits<juce::int64>::max(), std::numeric_limits<juce::int64>::min() });
        }
        auto& G = g.back();
        G.last = fi + 1;
        auto span = [&G] (juce::int64 x, juce::int64 y) { G.lo = juce::jmin (G.lo, juce::jmin (x, y)); G.hi = juce::jmax (G.hi, juce::jmax (x, y) + 1); };
        if (! isPrepType (e.type))
        {
            const auto s = liveSpan (e, sub, ca, cb, bpm);
            if (! sub) { ca = s.a; cb = s.b; }
            else { ca = juce::jmin (ca, s.a); cb = juce::jmax (cb, s.b); }
            span (s.a, s.b);
            continue;
        }
        const auto k = keyOf (e, bpm);
        const auto lo = k.s - prepBefore (k), hi = k.s + prepAfter (k);
        if (! sub) { ca = lo; cb = hi; }
        span (lo, juce::jmax (hi, k.s + k.n + prepAfter (k)));   // prep penceresi + kaynak bitişi (endsHere) + NRT penceresi
        span (k.s, k.s + k.n);
    }
    for (int i = 0; i < (int) g.size(); ++i) ix->byLo.push_back (i);
    std::sort (ix->byLo.begin(), ix->byLo.end(), [&g] (int x, int y) { return g[(size_t) x].lo < g[(size_t) y].lo; });
    juce::int64 m = std::numeric_limits<juce::int64>::min();
    for (int gi : ix->byLo) { m = juce::jmax (m, g[(size_t) gi].hi); ix->maxHi.push_back (m); }
    ix->ok = true;
    return ix;
}

void MadenciProcessor::queryFx (Lane& L, const FxIndex& ix, juce::int64 qs, juce::int64 qe)
{
    L.cand.clear();
    int lo = 0, hi = (int) ix.byLo.size();   // lo < qe olan ilk grup sayısı
    while (lo < hi) { const int mid = (lo + hi) / 2; if (ix.g[(size_t) ix.byLo[(size_t) mid]].lo < qe) lo = mid + 1; else hi = mid; }
    for (int i = lo - 1; i >= 0 && ix.maxHi[(size_t) i] > qs; --i)
        if (ix.g[(size_t) ix.byLo[(size_t) i]].hi > qs && L.cand.size() < L.cand.capacity()) L.cand.push_back (ix.byLo[(size_t) i]);   // grup sayısı <= kFxIdxCap = kapasite; koruma yine de
    std::sort (L.cand.begin(), L.cand.end());   // işlem sırası liste sırası kalsın
}

void MadenciProcessor::work (juce::Thread& t)
{
    while (! t.threadShouldExit())
    {
        if (isMaster.load()) { t.wait (-1); continue; }   // Controller Mode: hazırlık / önbellek işi yok, notify() (master'dan çıkış) uyandırır
        if (! ringsReady.load()) allocDsp();
        {
            const juce::ScopedLock l (workLock);
            for (auto& L : lanes) { const juce::SpinLock::ScopedLockType fl (L->fxLock); L->fxRetired.clear(); }   // audio thread'in bıraktığı eski listeler burada düşer
            for (auto& L : lanes) if (L->active) { L->state->fillSpares(); refreshPreps (*L); detectKeys (*L); publishFxIndex (*L); }
            const auto now = juce::Time::getMillisecondCounter();
            if (now - lastPlayMs.load() < 500)   // çalarken önümüzdeki parçaları önceden ayır: audio thread'de new olmasın
            {
                const auto ci = playPos.load() >> TrackState::kChunkBits;
                for (auto& L : lanes)
                    if (L->active) for (juce::int64 k = 0; k < 3; ++k) L->state->chunk (ci + k, true);
            }
            else if (now - lastPlayMs.load() > 2000)
                for (auto& L : lanes) if (L->state->dirty.load()) saveCache (*L->state);
        }
        // Olay güdümlü: efekt / BPM / state / seek / chunk sınırı / eksik hazırlık / blok sonu notify() ile uyandırır.
        // Zamanlı uyanma yalnızca (1) çalarken 250 ms güvenlik ağı (yakalama bitince 'hazır' bayrağı), (2) durduktan 2 sn sonra bir kez saveCache içindir.
        const auto since = juce::Time::getMillisecondCounter() - lastPlayMs.load();
        t.wait (since < 500 ? 250 : since <= 2000 ? (int) (2010 - since) : -1);
    }
}

// Efekt listesi / BPM / sr değiştiyse indeksi worker'da yeniden kurar ve audio thread'e yayınlar. Eski indeksin son referansı burada düşer.
void MadenciProcessor::publishFxIndex (Lane& L)
{
    const auto fx = L.state->getFlat();
    const double bpm = effBpm (lanes[0]->state->hostBpm.load());   // audio thread da lane 0'ınkini kullanır
    if (L.idxPub == nullptr || L.idxPub->fx != fx || L.idxPub->bpm != bpm || L.idxPub->sr != sr)
    {
        auto ix = buildFxIndex (fx, bpm);
        std::shared_ptr<const FxIndex> old;
        { const juce::SpinLock::ScopedLockType l (L.idxLock); old = std::exchange (L.idxPub, ix); }
        if (old != nullptr) L.idxRetired.push_back (std::move (old));
    }
    // audio thread'in hâlâ tuttuğu (use_count > 1) indeks kalır; yalnızca bizde kalanlar burada düşer
    L.idxRetired.erase (std::remove_if (L.idxRetired.begin(), L.idxRetired.end(), [] (const auto& r) { return r.use_count() == 1; }), L.idxRetired.end());
}

// Efektleri hazır olanlarla karşılaştırır. Kaynak tam yakalandıysa (sayfa sayfa) ve hazırlık eskiyse (konum / uzunluk / oda / not / tekrar / BPM değişti
// ya da bölgenin kaynağı yeniden çalındı) yeniden üretir. Eskimiş hazırlık listede kalabilir ama audio thread Key eşleşmedikçe onu çalmaz.
void MadenciProcessor::refreshPreps (Lane& L)
{
    auto& st = *L.state;
    const auto effects = st.getFlat();
    std::shared_ptr<const PrepSet> cur;
    { const juce::SpinLock::ScopedLockType l (L.swLock); cur = L.swPub; }

    const int tick = L.refreshTick.load();
    const int scanTick = st.rescanTick.load();
    const bool force = tick != L.lastTick || scanTick != L.lastScan;
    L.lastTick = tick; L.lastScan = scanTick;
    const double bpm = effBpm (st.hostBpm.load());

    std::unordered_map<int, std::shared_ptr<const Prep>> byId;   // id indeksi: eski hazırlık araması O(1)
    byId.reserve (cur->size());
    for (const auto& w : *cur) byId[w->id] = w;
    std::unordered_set<int> nextIds;
    PrepSet next;
    bool changed = false;
    for (const auto& e : *effects)
    {
        if (! isPrepType (e.type)) continue;
        const auto k = keyOf (e, bpm);
        std::shared_ptr<const Prep> p;
        if (const auto it = byId.find (e.id); it != byId.end()) p = it->second;
        // Kaynak ring'de varsa (ileri bakış: host sesi kLookSec önden verir) efekt koyulduğu / değiştirildiği anda render edilir. Tarama yok.
        if ((p == nullptr || ! (p->key == k) || force) && k.n > 0)
            if (auto n = e.type == ReverseReverb ? renderSwell (L, e, k, p) : e.type == Harmony ? renderHarmony (L, e, k, p) : renderStutter (L, e, k, p)) { if (n != p) changed = true; p = n; }
        if (p != nullptr) { next.push_back (p); nextIds.insert (p->id); }
        st.setReady (e.id, p != nullptr && p->key == k);   // soluk = kaynak henüz hiç duyulmadı
    }
    for (const auto& w : *cur)   // silinen efektler
        if (nextIds.count (w->id) == 0)
        {
            st.setReady (w->id, false);
            changed = true;
        }
    if (! changed) return;

    auto pub = std::make_shared<const PrepSet> (std::move (next));
    {
        const juce::SpinLock::ScopedLockType l (L.swLock);
        L.swPub = pub;
    }
    L.retired.push_back (cur);
    // audio thread (swCur) hâlâ tutuyorsa kalır: son referansın audio thread'de düşmesi (free) engellenir. Yalnızca bizde kalanlar düşer
    L.retired.erase (std::remove_if (L.retired.begin(), L.retired.end(), [] (const auto& r) { return r.use_count() == 1; }), L.retired.end());
}

// Reverse reverb: bölgenin ilk T örneğini ters çevir -> reverb -> tekrar ters çevir.
// Sonuç bölge başlangıcından önce biter (swell): t0 = start - T, uzunluk 2T. Çalma sırasında gecikmesiz okunur.
static juce::uint64 hashSrc (const std::vector<float>& v)   // FNV-1a, kaynak değişmedi mi diye
{
    juce::uint64 h = 1469598103934665603ull;
    for (float f : v) { std::uint32_t u; std::memcpy (&u, &f, 4); h = (h ^ u) * 1099511628211ull; }
    return h;
}

bool MadenciProcessor::readSrc (Lane& L, juce::int64 s, juce::int64 n, float* dst)
{
    // Kaynak: bir kez duyulmuş her ses (waveform'u görünen yer) önbellekte durur; tarama gerekmez, efekt koyulduğu / değiştirildiği anda render edilir
    return L.state->captured (s, n) && L.state->readAudio (s, n, dst);
}

// Scale otomatik (scaleAuto) olan Harmony / Vocoder efektlerinin key'ini kaynak sesten bulur, knob'u oraya çeker (geçmişe yazılmaz)
void MadenciProcessor::detectKeys (Lane& L)
{
    auto& st = *L.state;
    const auto fx = st.getEffects();
    std::unordered_map<int, int> found;
    auto visit = [&] (const Effect& f, const Effect& host)
    {
        if ((f.type != Harmony && f.type != Vocoder) || ! f.scaleAuto) return;
        const auto s = (juce::int64) std::llround (host.start * sr), n = (juce::int64) std::llround (juce::jmin (host.length, 20.0) * sr);
        if (n < (juce::int64) (0.3 * sr)) return;
        std::vector<float> src ((size_t) n);
        if (! readSrc (L, s, n, src.data())) return;   // kaynak henüz duyulmadı: sonra denenir
        const auto h = hashSrc (src) ^ (juce::uint64) n;
        if (const auto it = L.keyHash.find (f.id); it != L.keyHash.end() && it->second == h) return;
        L.keyHash[f.id] = h;
        const int key = harmony::detectScale (harmony::trackPitch (src, sr));
        if (key >= 0 && key != f.scale) found[f.id] = key;
    };
    for (const auto& e : *fx)
    {
        visit (e, e);
        for (const auto& s : e.subs) visit (s, e);
    }
    if (found.empty()) return;
    auto v = *st.getEffects();   // güncel liste üstüne uygula: araya giren kullanıcı düzenlemesi ezilmesin
    auto apply = [&] (Effect& f) { if (const auto it = found.find (f.id); it != found.end() && f.scaleAuto) f.scale = it->second; };
    for (auto& e : v) { apply (e); for (auto& s : e.subs) apply (s); }
    st.setEffectsSilent (std::move (v));
}

std::shared_ptr<const MadenciProcessor::Prep> MadenciProcessor::renderSwell (Lane& L, const Effect& e, const Key& k, const std::shared_ptr<const Prep>& old)
{
    const auto T = k.n, TT = prepBefore (k);   // T: kaynak bölge (bölgenin tamamı, istenildiği kadar uzun), TT: kuyruk = swell'in vokalden önceki süresi
    const int total = (int) (T + TT);
    std::vector<float> src ((size_t) T);
    if (! readSrc (L, k.s, T, src.data())) return nullptr;
    const auto h = hashSrc (src);
    if (old != nullptr && old->key == k && old->srcHash == h) return old;   // aynı kaynak + aynı ayar = aynı swell

    auto sw = std::make_shared<Prep>();
    sw->id = e.id; sw->key = k; sw->t0 = k.s - TT; sw->srcHash = h;

    std::vector<float> l ((size_t) total, 0.f);
    for (int i = 0; i < T; ++i) l[(size_t) i] = src[(size_t) (T - 1 - i)];

    // Mod: 0 chamber (eski ses), 1 hall (uzun, açık), 2 room (kısa, loş), 3 plate (parlak, yoğun). Oda knob'u her modda boyutu ölçekler.
    float size = k.a, damp = 0.35f;
    switch (k.div)
    {
        case 1: size = 0.4f + 0.6f * k.a;  damp = 0.25f; break;
        case 2: size = 0.45f * k.a;        damp = 0.55f; break;
        case 3: size = 0.3f + 0.5f * k.a;  damp = 0.08f; break;
        default: break;
    }
    // KUYRUK: yankının sönüm süresi (T60) kuyruk süresine ayarlanır (Freeverb: geri besleme = oda * 0.28 + 0.7, döngü ~35 ms), Oda / Mod ince ayar yapar;
    // kuyruk bölgesi ayrıca kosinüsle söndürülür, böylece kısa kuyruk gerçekten kısa kalır
    const double tailSec = (double) TT / sr, fb = std::pow (10.0, -3.0 * 0.035 / juce::jmax (0.05, tailSec));
    const float roomTail = juce::jlimit (0.f, 1.f, (float) ((fb - 0.7) / 0.28));
    size = juce::jlimit (0.f, 1.f, roomTail * (0.85f + 0.15f * juce::jlimit (0.f, 1.f, size)));
    auto r = l;
    juce::Reverb reverb;
    reverb.setSampleRate (sr);
    juce::Reverb::Parameters p;
    p.roomSize = size; p.damping = damp; p.wetLevel = 1.0f; p.dryLevel = 0.0f; p.width = 1.0f; p.freezeMode = 0.0f;
    reverb.setParameters (p);
    reverb.processStereo (l.data(), r.data(), total);
    for (juce::int64 i = 0; i < TT; ++i)
    {
        const float c = std::cos (juce::MathConstants<float>::halfPi * (float) i / (float) TT), g = c * c;
        l[(size_t) (T + i)] *= g; r[(size_t) (T + i)] *= g;
    }

    const float fade = (float) (0.03 * sr);   // başta/sonda tıkırtıyı önler
    for (auto& v : sw->d) v.resize ((size_t) total);
    for (int m = 0; m < total; ++m)
    {
        const float g = juce::jmin (1.f, (float) m / fade) * juce::jmin (1.f, (float) (total - 1 - m) / (fade * 0.33f));
        sw->d[0][(size_t) m] = l[(size_t) (total - 1 - m)] * g;
        sw->d[1][(size_t) m] = r[(size_t) (total - 1 - m)] * g;
    }
    return sw;
}

// Stutter: bölgenin ilk 'dilim' kadarı (nota süresi, projenin BPM'inden) vokal girmeden ÖNCE art arda tekrarlanır;
// son tekrar tam bölge başlangıcında biter ve gerçek vokal girer. Tekrarlar nota ızgarasına oturur (bölge dilimden kısaysa kalan sessizlik = ritmik boşluk).
// Reverb'li stutter'ın vokalin üstüne taşan kuyruğu (örnek)
int MadenciProcessor::stutterTail (const Key& k) const { return k.type == Stutter && k.rv > 0.f ? (int) (1.5 * sr) : 0; }

juce::int64 MadenciProcessor::prepBefore (const Key& k) const
{
    if (k.type == ReverseReverb) return juce::jmax<juce::int64> (1, (juce::int64) std::llround (revTailSec (k.rv) * sr));
    if (k.type == Stutter) return (juce::int64) std::llround (stutterSlice (k.div, k.bpm) * sr) * (juce::int64) k.a;
    return 0;
}

juce::int64 MadenciProcessor::prepAfter (const Key& k) const
{
    if (k.type == ReverseReverb) return k.n;
    if (k.type == Harmony) return k.n + (juce::int64) std::llround (kHarmonyTail * sr);
    return stutterTail (k);
}

// Harmony: bölgenin kaynağı (mono) -> perde izi (YIN) -> akor tonlarında armoni sesleri (lead = kuru ses, render'a girmez) (kendi perdesi / formantı / gecikmesi / konumu) -> stereo. Bkz. Harmony.h
std::shared_ptr<const MadenciProcessor::Prep> MadenciProcessor::renderHarmony (Lane& L, const Effect& e, const Key& k, const std::shared_ptr<const Prep>& old)
{
    const auto n = k.n;
    std::vector<float> src ((size_t) n);
    if (n <= 0 || ! readSrc (L, k.s, n, src.data())) return nullptr;
    const auto h = hashSrc (src);
    if (old != nullptr && old->key == k && old->srcHash == h) return old;

    auto p = std::make_shared<Prep>();
    p->id = e.id; p->key = k; p->t0 = k.s; p->srcHash = h;
    harmony::render (src, sr, (int) k.a, k.div, k.rv, k.b, (int) std::llround (kHarmonyTail * sr), p->d[0], p->d[1]);
    return p;
}

std::shared_ptr<const MadenciProcessor::Prep> MadenciProcessor::renderStutter (Lane& L, const Effect& e, const Key& k, const std::shared_ptr<const Prep>& old)
{
    const auto n = k.n;
    const auto slice = (juce::int64) std::llround (stutterSlice (k.div, k.bpm) * sr);
    const int reps = (int) k.a;
    std::vector<float> src ((size_t) n);
    if (n <= 0 || n > slice || ! readSrc (L, k.s, n, src.data())) return nullptr;

    const auto h = hashSrc (src);
    if (old != nullptr && old->key == k && old->srcHash == h) return old;

    auto p = std::make_shared<Prep>();
    p->id = e.id; p->key = k; p->t0 = k.s - slice * reps; p->srcHash = h;
    std::vector<float> m ((size_t) (slice * reps), 0.f);
    const float fin = (float) juce::jmax (1.0, 0.001 * sr), fout = (float) juce::jmax (1.0, 0.004 * sr);   // vurgu korunur, kesim tıkırtısı olmaz
    for (int r = 0; r < reps; ++r)
        for (juce::int64 j = 0; j < n; ++j)
            m[(size_t) (r * slice + j)] = src[(size_t) j] * juce::jmin (1.f, (float) (j + 1) / fin) * juce::jmin (1.f, (float) (n - j) / fout);
    if (k.rv > 0.f)   // REVERB: tekrarlar reverbden geçer, kuyruk vokalin üstüne taşar (kuyruk için tampon uzar)
    {
        const int total = (int) (slice * reps) + stutterTail (k);
        m.resize ((size_t) total, 0.f);
        auto r = m;
        juce::Reverb reverb;
        reverb.setSampleRate (sr);
        juce::Reverb::Parameters rp;
        rp.roomSize = 0.6f; rp.damping = 0.4f; rp.wetLevel = 0.6f * k.rv; rp.dryLevel = 0.5f; rp.width = 1.0f; rp.freezeMode = 0.0f;   // dryLevel 0.5 = birim kazanç (JUCE x2)
        reverb.setParameters (rp);
        reverb.processStereo (m.data(), r.data(), total);
        const int fo = (int) juce::jmin<juce::int64> (total, (juce::int64) (0.02 * sr));   // kuyruk sonunda tıkırtı olmasın
        for (int i = 0; i < fo; ++i) { const float g = (float) i / (float) fo; m[(size_t) (total - 1 - i)] *= g; r[(size_t) (total - 1 - i)] *= g; }
        p->d[0] = std::move (m);
        p->d[1] = std::move (r);
        return p;
    }
    p->d[0] = m;
    p->d[1] = std::move (m);
    return p;
}

void MadenciProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples(), mainCh = getChannelCountOfBus (false, 0);
    if (isMaster.load() || ! ringsReady.load (std::memory_order_acquire))   // master bus (Controller Mode; ring yok, worker uyur): ses aynen geçer, ama bu instance'ın penceresi (çizgi, tarama, Play / Locate beklemesi) transport'u görsün
    {
        hasExpected = false;   // master'dan çıkınca ilk blok seek gibi başlar (resetDsp + runStart)
        const auto ms = juce::Time::getMillisecondCounter();
        state->blockMs = ms;
        if (auto* ph = getPlayHead())
            if (auto info = ph->getPosition())
            {
                const bool pl = info->getIsPlaying();
                if (auto t = info->getTimeInSamples())
                {
                    state->playTime = (double) *t / sr;
                    if (pl) state->playWall = juce::Time::getMillisecondCounterHiRes() * 0.001; else state->stopMs = ms;
                }
                if (auto b = info->getBpm()) state->hostBpm = std::round (*b * 100.0) / 100.0;
                state->playing = pl;
            }
        return;
    }
    if (mainCh < 1 || buffer.getNumChannels() < 1) return;   // Ek giriş kanalları (bus lane'leri) buffer'da ana kanallardan sonra gelir: dokunma

    // Plugin Nap'i (host uyutması) atlatma denemesi: çıkışa ~-140 dBFS (duyulmaz) sürekli sinyal. Uyuyan plugin swell'i çalamaz / kaynağı yakalayamaz.
    // Giriş ile karar veren host'larda işe yaramaz: orada Nap'i host'tan kapatmak gerekir.
    auto keepAwake = [&]
    {
        for (int c = 0; c < mainCh && c < 2; ++c)
        {
            float* d = buffer.getWritePointer (c);
            for (int i = 0; i < n; ++i)
            {
                napSeed ^= napSeed << 13; napSeed ^= napSeed >> 17; napSeed ^= napSeed << 5;
                d[i] += ((float) (napSeed & 0xffff) * (1.f / 32768.f) - 1.f) * 1e-7f;
            }
        }
    };

    const auto nowMs = juce::Time::getMillisecondCounter();
    for (int i = 0; i <= kAux; ++i)
    {
        auto& L = *lanes[i];
        if (i > 0)
        {
            L.nCh = getChannelCountOfBus (true, i);
            L.firstCh = L.nCh > 0 ? getChannelIndexInProcessBlockBuffer (true, i, 0) : 0;
            if ((L.nCh > 0) != L.active.load()) { L.active = L.nCh > 0; worker.notify(); }   // yeni lane: worker yedek chunk + indeks hazırlasın
            L.state->hidden = L.nCh <= 0;
        }
        if (! L.active) continue;
        L.state->blockMs = nowMs;
        {
            // Yeni liste geldiyse eskisi (ve indeks referansı) free edilmek yerine worker'a bırakılır; kilit / yer yoksa bu blokta eskisiyle devam
            const juce::SpinLock::ScopedTryLockType fl (L.fxLock);
            std::shared_ptr<const std::vector<Effect>> nf;
            if (fl.isLocked() && L.fxRetired.size() + 1 <= L.fxRetired.capacity() && L.state->tryGetFlat (nf) && nf != L.fx)
            {
                L.fxRetired.push_back (std::move (L.fx));
                L.fx = std::move (nf);
            }
        }
        { const juce::SpinLock::ScopedTryLockType l (L.swLock); if (l.isLocked()) L.swCur = L.swPub; }
        { const juce::SpinLock::ScopedTryLockType l (L.idxLock); if (l.isLocked()) L.idxCur = L.idxPub; }
    }

    bool playing = true, havePos = false;
    juce::int64 pos = internalPos;
    if (auto* ph = getPlayHead())
        if (auto info = ph->getPosition())
        {
            playing = info->getIsPlaying();
            if (auto t = info->getTimeInSamples()) { pos = *t; havePos = true; }
            if (auto b = info->getBpm()) { const auto nb = std::round (*b * 100.0) / 100.0; if (nb != bpmHost) { bpmHost = nb; for (auto& L : lanes) L->state->hostBpm = nb; worker.notify(); } }   // 0.01'e yuvarla: float gürültüsü hazırlıkları geçersiz kılmasın
        }
    if (! havePos) internalPos += n;

    for (auto& L : lanes) if (L->active) L->state->playing = playing;
    if (! playing)   // durunca dry geçir
    {
        if (havePos)   // yalnızca atomic yazma: DAW'ın durmuşken değişen konumunu UI görsün (audio thread'de kilit / ayırma yok)
            for (auto& L : lanes) if (L->active) { L->state->playTime = (double) pos / sr; L->state->stopMs = nowMs; }
        hasExpected = false;
        keepAwake();
        return;
    }

    lastPlayMs = juce::Time::getMillisecondCounter();
    if (! hasExpected || pos != expectedPos)   // seek / loop: yeni oynatma parçası
    {
        resetDsp(); runStart = pos;
        worker.notify();   // oynatma başladı / seek: idle uykusundan çık, chunk'ları önceden ayır
        for (auto& L : lanes) { L->curBucket = -1; L->heard = false; L->runStartA = pos; L->head = pos - 1; }
    }
    expectedPos = pos + n;
    hasExpected = true;
    playPos = pos;
    if (const auto ci = pos >> TrackState::kChunkBits; ci != notifiedChunk) { notifiedChunk = ci; worker.notify(); }   // yeni chunk: worker önümüzdekileri ayırır
    const double wall = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const double bpm = effBpm (lanes[0]->state->hostBpm.load());
    const bool calib = lanes[0]->state->calib.load();

    // EXPORT / offline render (gerçek zamandan hızlı): worker yetişemez, hazırlık geç gelir ve efekt kesik çalar.
    // Bu modda eksik hazırlık, kaynak önbellekteyse bloktan ÖNCE burada senkron üretilir (gerçek zamanda asla çalışmaz).
    if (isNonRealtime())
    {
        bool miss = false;
        for (auto& Lp : lanes)
        {
            auto& L = *Lp;
            if (! L.active) continue;
            auto scan = [&] (size_t from, size_t to)
            {
                for (size_t j = from; j < to; ++j)
                {
                    const auto& e = (*L.fx)[j];
                    if (e.muted || ! isPrepType (e.type)) continue;
                    const auto k = keyOf (e, bpm);
                    if (k.n <= 0) continue;
                    if (k.s - prepBefore (k) >= pos + n + srI || k.s + (k.type == Stutter ? k.n : 0) + prepAfter (k) <= pos) continue;   // yaklaşan (1 sn içinde) ya da çalan efektler
                    bool ok = false;
                    for (const auto& pp : *L.swCur) if (pp->id == e.id && pp->key == k) ok = true;
                    if (! ok && L.state->captured (k.s, k.n)) miss = true;
                }
            };
            if (useFxIndex (L, bpm)) { const auto& ix = *L.idxCur; queryFx (L, ix, pos, pos + n + srI); for (int gi : L.cand) scan (ix.g[(size_t) gi].first, ix.g[(size_t) gi].last); }
            else scan (0, L.fx->size());
        }
        if (miss)
        {
            refreshNow();
            for (auto& Lp : lanes) { const juce::SpinLock::ScopedLockType l (Lp->swLock); Lp->swCur = Lp->swPub; }
        }
    }

    const float edgeN = (float) juce::jmax (1.0, 0.002 * sr), thickWin = (float) (0.05 * sr);
    float* o0 = buffer.getWritePointer (0);
    float* o1 = mainCh > 1 ? buffer.getWritePointer (1) : nullptr;

    // Lane 0 yerinde (dry = giriş) işlenir, ek lane'ler (bus kanalları) kendi girişlerinden okuyup çıkışa efekt EKLER.
    for (int li = 0; li <= kAux; ++li)
    {
        auto& L = *lanes[li];
        if (! L.active) continue;
        auto& st = *L.state;
        st.dirty = true;
        st.playTime = (double) (pos - Ld) / sr;   // duyulan konum (PDC sonrası)
        st.playWall = wall;
        const juce::int64 opos = pos - Ld;        // efekt zaman çizgisinde bu bloğun başı (çıkış)

        // Bu blokta çalınacak hazır swell / stutter'lar ve Kalın Ses / Tape Stop / Fan bölgeleri. Efektle birebir eşleşmeyen (eski) hazırlık çalınmaz.
        L.plays.clear();
        L.live.clear();
        L.grp.clear();
        bool endsHere = false, needRender = false;
        // Alt efekt (EKLE) kuru sese değil, ana efektin ürettiği sese uygulanır: ana efekt bir grup açar (cgi), alt efektler sırayla o sesi işler.
        // ca / cb: grubun sesinin aralığı (örnek). Reverse Reverb / Stutter alt efektleri kaynak kaydından hazırlandığı için zincirlenemez, eskisi gibi çalar.
        int cid = 0, cgi = -1; juce::int64 ca = 0, cb = 0;
        const auto& fxv = *L.fx;
        auto openGroup = [&] (size_t fi)
        {
            bool has = false, ring = false;
            for (size_t j = fi + 1; j < fxv.size() && fxv[j].parent == fxv[fi].id; ++j)
                if (! fxv[j].muted && fxv[j].type != ReverseReverb && fxv[j].type != Stutter) { has = true; ring = ring || fxv[j].type == Delay || fxv[j].type == TapeStop; }
            cgi = -1;
            if (has && L.grp.size() < L.grp.capacity()) { L.grp.emplace_back(); L.grp.back().wr = ring; cgi = (int) L.grp.size() - 1; }
        };
        // Yalnızca bu bloğun aralığına değen gruplar (ana efekt + alt efektleri) taranır, hepsi değil. Grup durumu (cid / cgi / ca / cb) grup içinde kalır.
        auto scanRange = [&] (size_t from, size_t to)
        {
        cid = 0; cgi = -1;
        for (size_t fi = from; fi < to; ++fi)
        {
            const auto& e = fxv[fi];
            const bool sub = e.parent != 0;
            if (! sub) { cid = e.id; cgi = -1; }
            if (! isPrepType (e.type))
            {
                if (e.muted || L.live.size() >= L.live.capacity()) continue;
                if (sub && (e.parent != cid || cgi < 0)) continue;
                const auto sp = liveSpan (e, sub, ca, cb, bpm);   // aktif aralık (indeksle ortak)
                const auto a = sp.a, b = sp.b, dd = sp.dd, sa = sp.sa, sn = sp.sn; const int rr = sp.rr;
                if (! sub) { openGroup (fi); ca = a; cb = b; }
                else { ca = juce::jmin (ca, a); cb = juce::jmax (cb, b); }
                if (b > opos && a < opos + n)
                {
                    L.live.push_back ({ &e, Mod::make (e, (double) a, (double) (b - a), bpm, sr), a, b, dd, sa, sn, rr });
                    L.live.back().gi = cgi; L.live.back().sub = sub;
                    if (e.type == Thick) { L.live.back().ratio = std::pow (2.f, e.p[0] / 12.f); L.live.back().aPitch = hasCurve (e, 0); }
                    if (e.type == Phone) { L.live.back().pm = juce::jlimit (0, 3, e.mode); L.live.back().aMode = hasCurve (e, 5); }   // karakter: knob değeri / otomasyon
                    if (e.type == Burn || e.type == Vocoder) { L.live.back().pm = juce::jlimit (0, 3, e.mode); L.live.back().aMode = hasCurve (e, 5); }
                    if (e.type == Wider || e.type == Burn) L.live.back().aPitch = hasCurve (e, 0);   // Genişlik / Sıcaklık otomasyonu
                    if (e.type == Vocoder) { L.live.back().aScale = hasCurve (e, 13); L.live.back().bands = juce::jlimit (4, 32, juce::roundToInt (autoKnob (e, 0, 0.0))); }   // Bant sayısı efekt başındaki değerle
                    if (e.type == TapeStop) L.live.back().rel = autoKnob (e, 1, 1.0);   // geri açılma süresi: eğrinin bitiş değeri
                    L.live.back().pp = e.pingPong && mainCh > 1;   // mono kanalda ping pong anlamsız
                    if (e.type == Delay)
                    {
                        auto& v = L.live.back();
                        v.aReps = hasCurve (e, 0); v.aPP = mainCh > 1 && hasCurve (e, 7); v.aDark = hasCurve (e, 10);
                        v.s0 = juce::jmax<juce::int64> (juce::jmax<juce::int64> (0, runStart), sa); v.s1 = sa + sn;   // geçerli kaynak örnekleri
                        for (int k = 1; k <= rr; ++k) v.g[k - 1] = e.p[1] * (float) (rr - k + 1) / (float) rr;
                    }
                }
                continue;
            }
            const auto k = keyOf (e, bpm);
            const auto last = k.s + k.n - 1;
            if (k.n > 0 && last >= pos && last < pos + n) endsHere = true;   // kaynak şimdi çalındı -> blok sonunda yenile
            const auto lo = k.s - prepBefore (k), hi = k.s + prepAfter (k);   // prep penceresi: [lo, hi)
            if (! sub) { openGroup (fi); ca = lo; cb = hi; }
            if (lo >= opos + n || hi <= opos) continue;   // bu blokta çalmaz: aramaya / Mod::make'e gerek yok
            bool have = false;
            for (const auto& p : *L.swCur)
                if (p->id == e.id)
                {
                    if (! e.muted && p->key == k && L.plays.size() < L.plays.capacity())
                    {
                        L.plays.push_back ({ p.get(), e.p[fxInfo (e.type).n - 1], Mod::make (e, (double) p->t0, (double) p->d[0].size(), bpm, sr) });
                        if (! sub) L.plays.back().gi = cgi;
                        have = true;
                    }
                    break;
                }
            if (! have && ! e.muted && st.captured (k.s, k.n)) needRender = true;   // kaynak önbellekte, hazırlık eksik / eski: worker beklemesin
        }
        };
        const auto qs = juce::jmin (opos, pos), qe = juce::jmax (opos, pos) + n;   // pencere / bitiş (endsHere, ham konum) kontrollerinin ikisini de kapsar
        if (useFxIndex (L, bpm)) { const auto& ix = *L.idxCur; queryFx (L, ix, qs, qe); for (int gi : L.cand) scanRange (ix.g[(size_t) gi].first, ix.g[(size_t) gi].last); }
        else scanRange (0, fxv.size());

        juce::int64 bk = 0, bkNext = 0;   // bucket ve bir sonrakinin ilk örneği: tin >= bkNext olunca yeniden hesapla
        // Smart Idle / DSP fast-path: bu blokta çalan hazırlık, canlı efekt (kuyruklar liveSpan aralığında zaten dahil) ve kalibrasyon yoksa
        // per-sample efekt işleme atlanır. Waveform yakalama, giriş ring'i ve gecikmeli kuru ses aynen çalışır.
        const bool fxIdle = L.plays.empty() && L.live.empty() && ! (li == 0 && calib);
        if (fxIdle)   // efekt durumları döngüdeki "etkin değil" sıfırlamasıyla aynı şekilde bir kez sıfırlanır
        {
            L.thickId = -1; L.darkOn = false; L.phoneOn = false; L.sthickId = -1; L.sdarkOn = false; L.sphoneOn = false;
            for (auto& X : L.xfx) for (bool& on : X.on) on = false;
        }
        const juce::int64 seekGrace = runStart == 0 ? 0 : juce::jmax<juce::int64> (srI / 20, 2 * (juce::int64) n);   // 0'dan başlayan oynatmada bekleme yok
        const float* i0 = li == 0 ? o0 : buffer.getReadPointer (L.firstCh);
        const float* i1 = li == 0 ? (o1 != nullptr ? o1 : o0) : (L.nCh > 1 ? buffer.getReadPointer (L.firstCh + 1) : i0);

        for (int i = 0; i < n; ++i)
        {
            const juce::int64 rin = pos + i;                 // ham giriş konumu (host bu kadar önden verir)
            const float raw[2] = { i0[i], i1[i] };

            if (rin >= 0)
            {
                if (rin - runStart >= seekGrace)   // seek sonrası ilk bloklar host'tan eski konumun sesi gelebilir: yeni konuma waveform yazılmaz
                {
                // waveform: dilim = 1/200 sn, tam bölme (örnek hızından bağımsız, zamanla kayma yok). Sessiz dilimler kaydedilmez.
                if (rin >= bkNext) { bk = rin * TrackState::kPerSec / srI; bkNext = ((bk + 1) * srI + TrackState::kPerSec - 1) / TrackState::kPerSec; }
                const auto b = bk;
                if (b < TrackState::kBuckets)
                {
                    if (b != L.curBucket)
                    {
                        // biten dilim: sessizse hemen silme (host kesintisi / dilim başındaki sıfır geçişi waveform'u bozmasın);
                        // ancak kEraseRun dilim (50 ms) üst üste sessiz kalırsa o sessiz aralık silinir
                        if (L.curBucket >= 0 && ! L.curPartial)
                        {
                            if (L.curPeak > kSilence) { L.silRun = 0; L.heard = true; }
                            else if (L.heard && ++L.silRun >= kEraseRun)
                                for (juce::int64 j = juce::jmax<juce::int64> (0, L.curBucket - (L.silRun == kEraseRun ? kEraseRun - 1 : 0)); j <= L.curBucket; ++j)
                                    st.peaks[(size_t) j].store (-1.f, std::memory_order_relaxed);
                        }
                        const bool mid = L.curBucket < 0 && (rin * TrackState::kPerSec) % srI != 0;   // oynatma dilimin ortasında başladı: başı duyulmadı, eskiyi koru
                        L.curPeak = mid ? juce::jmax (0.f, st.peaks[(size_t) b].load (std::memory_order_relaxed)) : 0.f;
                        L.curPartial = mid;
                        if (L.curBucket < 0) L.silRun = 0;
                        L.curBucket = b;
                    }
                    L.curPeak = juce::jmax (L.curPeak, std::abs (raw[0]), std::abs (raw[1]));
                    if (L.curPeak > kSilence && st.peaks[(size_t) b].load (std::memory_order_relaxed) != L.curPeak) st.peaks[(size_t) b].store (L.curPeak, std::memory_order_relaxed);   // yalnızca duyulan dilim yazılır
                }
                }
                st.putAudio (rin, 0.5f * (raw[0] + raw[1]));   // diske yazılacak waveform önbelleği
                if ((rin & 255) == 255 && rin - runStart >= 255) st.markPage (rin);   // sayfa baştan sona bu oynatmada yazıldı
            }

            // Giriş ring'e yazılır; efektler ve kuru ses kLookSec geriden okur (swell / stutter kaynağına ileri bakış)
            const juce::int64 tin = rin - Ld;                // efekt zaman çizgisi = duyulan konum
            float in[2] = { 0.f, 0.f };
            if (L.ring[0].size() > 0)
            {
                if (rin >= 0) for (int c = 0; c < 2; ++c) L.ring[c][(size_t) (rin & L.ringMask)] = raw[c];
                if (tin >= 0 && tin >= runStart) for (int c = 0; c < 2; ++c) in[c] = L.ring[c][(size_t) (tin & L.ringMask)];
            }
            if (li == 0) { o0[i] = in[0]; if (o1 != nullptr) o1[i] = in[1]; }   // kuru ses gecikmeli geçer
            if (fxIdle)
            {
                if (L.sring[0].size() > 0 && tin >= 0) for (int c = 0; c < 2; ++c) L.sring[c][(size_t) (tin & L.ringMask)] = 0.f;   // efekt yok: alt ring'e sessizlik
                continue;
            }

            float add[2] = { 0.f, 0.f }, gs[2] = { 0.f, 0.f };   // gs: alt Delay / Tape Stop'un okuyacağı, ana efektlerin ürettiği ses
            for (auto& g : L.grp) g.g[0] = g.g[1] = 0.f;
            // Ana efekt: ürettiği ses (kazançlı) çıkışa eklenir ve grubuna yazılır. Alt efekt: grubun sesini işler, değişimi çıkışa ekler.
            auto putAdd = [&] (int gi, bool isSub, const float* y, float wg)   // toplamsal: y, sesin ÜSTÜNE eklenir
            {
                const float d0 = y[0] * wg, d1 = y[1] * wg;
                add[0] += d0; add[1] += d1;
                if (gi < 0) return;
                auto& G = L.grp[(size_t) gi];
                if (isSub) { G.g[0] += d0; G.g[1] += d1; }
                else { G.g[0] = d0; G.g[1] = d1; if (G.wr) { gs[0] += d0; gs[1] += d1; } }
            };
            auto putRep = [&] (int gi, bool isSub, const float* y, float wg)   // yerine geçen: wg oranında kuru sesin (alt efektte grubun sesinin) yerini alır
            {
                for (int c = 0; c < 2; ++c)
                {
                    const float base = isSub ? L.grp[(size_t) gi].g[c] : (li == 0 ? in[c] : 0.f);   // Ek lane'lerde kuru ses çıkışta yok: sadece efekt eklenir
                    const float d = wg * (y[c] - base);
                    add[c] += d;
                    if (isSub) L.grp[(size_t) gi].g[c] += d;
                }
                if (gi < 0 || isSub) return;
                auto& G = L.grp[(size_t) gi];
                G.g[0] = wg * y[0]; G.g[1] = wg * y[1];
                if (G.wr) { gs[0] += G.g[0]; gs[1] += G.g[1]; }
            };
            for (const auto& pl : L.plays)
            {
                const auto k = tin - pl.p->t0;
                if (k >= 0 && k < (juce::int64) pl.p->d[0].size())
                {
                    float s[2] = { pl.p->d[0][(size_t) k] * pl.gain, pl.p->d[1][(size_t) k] * pl.gain };
                    pl.mod.apply (tin, s);
                    putAdd (pl.gi, false, s, pl.mod.wet (tin));
                }
            }

            bool tAct = false, dkAct = false, phAct = false, stAct = false, sdAct = false, spAct = false;   // s*: alt efektlerin durumu
            bool xAct[2][3] = {};   // Wider / Burn / Vocoder: [alt efekt][tip]
            for (const auto& v : L.live)
            {
                if (tin < v.a || tin >= v.b) continue;
                const auto& e = *v.e;
                const float* xin = v.sub ? L.grp[(size_t) v.gi].g : in;   // alt efekt: ana efektin ürettiği ses, ana efekt: kuru giriş
                std::vector<float>* RG = v.sub ? L.sring : L.ring;       // Delay / Tape Stop'un okuduğu geçmiş
                float s[2] = { xin[0], xin[1] };
                if (e.type == Thick)   // toplamsal: kuru ses duruyor, kalın kopya eklenir
                {
                    auto* PS = v.sub ? L.sps : L.ps; int& tid = v.sub ? L.sthickId : L.thickId;
                    (v.sub ? stAct : tAct) = true;
                    if (e.id != tid) { tid = e.id; PS[0].reset(); PS[1].reset(); }
                    const float ratio = v.aPitch ? std::pow (2.f, autoKnob (e, 0, ((double) tin - v.mod.a) * v.mod.invLen) / 12.f) : v.ratio;   // Pitch otomasyonu
                    pitchShift2 (PS[0], PS[1], xin[0], xin[1], (1.f - ratio) / thickWin, thickWin, s[0], s[1]);
                    s[0] *= e.p[1]; s[1] *= e.p[1];
                    v.mod.apply (tin, s);
                    putAdd (v.gi, v.sub, s, v.mod.wet (tin));
                    continue;
                }
                if (e.type == Delay)   // toplamsal: bölgenin sesi nota aralığıyla tekrar tekrar geri gelir, her yankı bir öncekinden kısık
                {
                    float d2[2] = { 0.f, 0.f };
                    const double xa = v.aReps || v.aPP || v.aDark ? ((double) tin - v.mod.a) * v.mod.invLen : 0.0;   // otomasyon konumu
                    const int reps = v.aReps ? delayRepsAt (e, bpm, xa) : v.reps;
                    const bool pp = v.aPP ? autoKnob (e, 7, xa) > 0.5f : v.pp, dk = v.aDark ? autoKnob (e, 10, xa) > 0.5f : e.dark;
                    if (RG[0].size() > 0)
                        for (int k = 1; k <= reps; ++k)
                        {
                            const juce::int64 src = tin - (juce::int64) k * v.d;
                            if (src < v.s0 || src >= v.s1) continue;
                            const float fo = (float) (src - v.sa), fe = (float) (v.sn - 1 - (src - v.sa));
                            const float edge = (fo >= edgeN && fe >= edgeN) ? 1.f : juce::jmin (1.f, fo / edgeN, fe / edgeN);   // sadece 2 ms'lik kenarlarda bölme
                            const float g = (v.aReps ? e.p[1] * (float) (reps - k + 1) / (float) reps : v.g[k - 1]) * edge;
                            const size_t ri = (size_t) (src & L.ringMask);
                            if (pp) d2[(k & 1) != 0 ? 0 : 1] += 0.5f * (RG[0][ri] + RG[1][ri]) * g;   // PING PONG: tek yankı sırayla sol, çift yankı sağ
                            else for (int c = 0; c < 2; ++c) d2[c] += RG[c][ri] * g;
                        }
                    if (dk)   // KARANLIK SES: yankılar alçak geçiren filtreden geçer
                    {
                        auto* D1 = v.sub ? L.sdk1 : L.dk1; auto* D2 = v.sub ? L.sdk2 : L.dk2; bool& dOn = v.sub ? L.sdarkOn : L.darkOn;
                        (v.sub ? sdAct : dkAct) = true;
                        if (! dOn) { for (int c = 0; c < 2; ++c) { D1[c].reset(); D2[c].reset(); } dOn = true; }
                        for (int c = 0; c < 2; ++c) d2[c] = D2[c].process (D1[c].process (d2[c]));
                    }
                    v.mod.apply (tin, d2);
                    putAdd (v.gi, v.sub, d2, v.mod.wet (tin));
                    continue;
                }
                if (e.type == TapeStop)   // yavaşlama (hız 1 -> 0, okuma konumu a + S (u - u²/2)), sonra 'Bitiş' ms'lik geri açılma (hız 0 -> 1); ses hızla birlikte kısılıp açılır
                {
                    const double D = (double) (v.b - v.a), R = juce::jmin ((double) v.rel * 0.001 * sr, D * 0.8), S = D - R, x = (double) (tin - v.a);
                    double rp, gA;
                    if (x < S) { const double u = x / S; rp = (double) v.a + S * (u - 0.5 * u * u); gA = std::pow (juce::jmax (0.0, 1.0 - u), 0.7); }
                    else { const double q = (x - S) / R; rp = (double) v.a + 0.5 * S + 0.5 * R * q * q; gA = std::pow (juce::jlimit (0.0, 1.0, q), 0.7); }
                    s[0] = s[1] = 0.f;   // shortcut: seek ile bölgenin ortasına inildiyse okunamayan kısım sessiz kalır
                    if (rp >= (double) runStart && RG[0].size() > 0)
                    {
                        const auto i = (juce::int64) std::floor (rp);
                        const float fr = (float) (rp - (double) i), g = (float) gA * e.p[2];
                        for (int c = 0; c < 2; ++c)
                        {
                            const auto& r = RG[c];
                            s[c] = (r[(size_t) (i & L.ringMask)] + (r[(size_t) ((i + 1) & L.ringMask)] - r[(size_t) (i & L.ringMask)]) * fr) * g;
                        }
                    }
                }
                if (e.type == Fan) { s[0] *= e.p[0]; s[1] *= e.p[0]; }
                else if (e.type == Phone)   // Phone / Radio / Walkie-Talkie / Amplifier (bkz. PhoneChain)
                {
                    auto* PH = v.sub ? L.sphn : L.phn; bool& pOn = v.sub ? L.sphoneOn : L.phoneOn;
                    (v.sub ? spAct : phAct) = true;
                    if (! pOn) { for (int c = 0; c < 2; ++c) PH[c].reset(); pOn = true; }
                    const int pm = v.aMode ? juce::jlimit (0, 3, juce::roundToInt (autoKnob (e, 5, ((double) tin - v.mod.a) * v.mod.invLen))) : v.pm;
                    for (int c = 0; c < 2; ++c) { PH[c].setMode (pm); s[c] = PH[c].process (xin[c]) * e.p[0]; }
                }
                else if (e.type == Wider || e.type == Burn || e.type == Vocoder)
                {
                    auto& X = L.xfx[v.sub ? 1 : 0]; const int xi = e.type - Wider;
                    xAct[v.sub ? 1 : 0][xi] = true;
                    if (! X.on[xi])
                    {
                        X.on[xi] = true;
                        if (e.type == Wider) X.wid.reset(); else if (e.type == Burn) { X.brn[0].reset(); X.brn[1].reset(); } else X.voc.reset();
                    }
                    const double xa = v.aPitch || v.aMode || v.aScale ? ((double) tin - v.mod.a) * v.mod.invLen : 0.0;   // otomasyon konumu
                    if (e.type == Wider)
                    {
                        s[0] = xin[0]; s[1] = xin[1];
                        if (mainCh > 1) X.wid.process (s[0], s[1], juce::jlimit (0.f, 1.f, (v.aPitch ? autoKnob (e, 0, xa) : e.p[0]) * 0.01f));   // mono kanalda genişletme anlamsız
                    }
                    else if (e.type == Burn)
                    {
                        const float h = juce::jlimit (0.f, 1.f, (v.aPitch ? autoKnob (e, 0, xa) : e.p[0]) * 0.01f);
                        const bool beast = (v.aMode ? juce::roundToInt (autoKnob (e, 5, xa)) : v.pm) >= 1;
                        for (int c = 0; c < 2; ++c) { X.brn[c].setup (h, beast); s[c] = X.brn[c].process (xin[c]); }
                    }
                    else
                    {
                        const int vm = v.aMode ? juce::jlimit (0, 3, juce::roundToInt (autoKnob (e, 5, xa))) : v.pm;
                        const int sc = v.aScale ? juce::jlimit (0, 23, juce::roundToInt (autoKnob (e, 13, xa))) : e.scale;
                        X.voc.process (xin[0], xin[1], s[0], s[1], vm, sc, v.bands);
                    }
                    s[0] *= e.p[1]; s[1] *= e.p[1];
                }
                v.mod.apply (tin, s);   // Fan tipinde s = kuru ses, FAN uygulanır
                // Kuru sesin yerini alır; kenarlarda 2 ms yumuşak geçiş. Ek lane'lerde kuru ses çıkışta yok: sadece efekt eklenir.
                const float edgeE = e.type == TapeStop ? (float) juce::jmax (1.0, 0.015 * sr) : edgeN;   // tape geri açılınca canlı sese 15 ms'lik geçiş
                const float fa = (float) (tin - v.a), fb = (float) (v.b - tin);
                const float w = (fa >= edgeN && fb >= edgeE) ? 1.f : juce::jmin (1.f, fa / edgeN, fb / edgeE);   // bölme sadece kenarlarda
                const float wg = w * v.mod.wet (tin);   // DRY/WET: kuru sesin (alt efektte ana efektin sesinin) yerini alma oranı
                putRep (v.gi, v.sub, s, wg);
            }
            if (! tAct) L.thickId = -1;
            if (! dkAct) L.darkOn = false;
            if (! phAct) L.phoneOn = false;
            if (! stAct) L.sthickId = -1;
            if (! sdAct) L.sdarkOn = false;
            if (! spAct) L.sphoneOn = false;
            for (int k = 0; k < 2; ++k) for (int j = 0; j < 3; ++j) if (! xAct[k][j]) L.xfx[k].on[j] = false;
            if (L.sring[0].size() > 0 && tin >= 0) for (int c = 0; c < 2; ++c) L.sring[c][(size_t) (tin & L.ringMask)] = gs[c];   // ana efektlerin ürettiği ses (alt Delay / Tape Stop için)

            if (li == 0 && calib && tin >= 0)   // senkron kalibrasyonu: her tam saniyede kısa tık, arayüz de aynı anda yanıp söner
            {
                if (tin % srI == 0) clickLeft = clickLen;
                if (clickLeft > 0)
                {
                    const float v = 0.5f * std::sin (juce::MathConstants<float>::twoPi * 1800.f * (float) (clickLen - clickLeft) / (float) sr) * (float) clickLeft / (float) clickLen;
                    add[0] += v; add[1] += v; --clickLeft;
                }
            }

            o0[i] += add[0];
            if (o1 != nullptr) o1[i] += add[1];
        }
        L.head.store (pos + n - 1);   // worker: ring bu konuma kadar yazıldı
        if (endsHere) { ++L.refreshTick; worker.notify(); }
        if (needRender) worker.notify();
    }

    keepAwake();
    if (silentNow()) for (int c = 0; c < mainCh; ++c) buffer.clear (c, 0, n);   // kaynak taraması: tarama sırasında vokal duyulmaz
}

void MadenciProcessor::updateTrackProperties (const TrackProperties& p)
{
    if (p.colour.has_value()) state->hostColour = p.colour->getARGB();
    if (p.name.has_value() && p.name->isNotEmpty())
    {
        state->name = *p.name; hostNamed = true;   // host'taki track adı
        // Master bus'a atılan instance yok sayılır: listede görünmez, ses olduğu gibi geçer. shortcut: host master'ı adıyla bildirir (VST3 başka yol vermiyor), özel adlandırılmış master kaçar
        static const char* const names[] = { "master", "main", "master bus", "masterbus", "main bus", "main out", "main output", "stereo out", "stereo output", "mix bus", "mixbus", "ana çıkış", "ana cikis" };
        const auto nm = p.name->trim().toLowerCase();
        const bool master = std::any_of (std::begin (names), std::end (names), [&] (const char* n) { return nm == juce::String::fromUTF8 (n); });
        if (isMaster.exchange (master) && ! master) worker.notify();   // master'dan çıkış: worker ring'leri ayırır
        state->hidden = master;
    }
}

juce::AudioProcessorEditor* MadenciProcessor::createEditor() { return new MadenciEditor (*this); }

static void writeEffect (juce::XmlElement* x, const Effect& e)
{
    x->setAttribute ("type", e.type);
    x->setAttribute ("start", e.start);
    x->setAttribute ("length", e.length);
    x->setAttribute ("p0", (double) e.p[0]);
    x->setAttribute ("p1", (double) e.p[1]);
    x->setAttribute ("p2", (double) e.p[2]);
    x->setAttribute ("div", e.div);
    x->setAttribute ("mute", e.muted);
    x->setAttribute ("fan", e.fan);
    x->setAttribute ("fdiv", e.fanDiv);
    x->setAttribute ("fdepth", (double) e.fanDepth);
    x->setAttribute ("fin", e.fadeIn);
    x->setAttribute ("fout", e.fadeOut);
    x->setAttribute ("finc", (double) e.fadeInC);
    x->setAttribute ("foutc", (double) e.fadeOutC);
    x->setAttribute ("ppos", (double) e.panPos);
    x->setAttribute ("dark", e.dark);
    x->setAttribute ("wet", (double) e.wet);
    x->setAttribute ("pp", e.pingPong);
    x->setAttribute ("mode", e.mode);
    x->setAttribute ("fsm", (double) e.fanSmooth);
    x->setAttribute ("rv", (double) e.reverb);
    x->setAttribute ("tail", (double) e.tail);
    x->setAttribute ("rnd", (double) e.rnd);
    x->setAttribute ("scl", e.scale);
    x->setAttribute ("sauto", e.scaleAuto);
    if (hasWet (e))
    {
        juce::StringArray wv;
        for (float v : e.wc) wv.add (juce::String (v, 3));
        x->setAttribute ("wcv", wv.joinIntoString (" "));
    }
    if (hasLvl (e))
    {
        juce::StringArray lv;
        for (float v : e.lvl) lv.add (juce::String (v, 3));
        x->setAttribute ("lvl", lv.joinIntoString (" "));
    }
    if (hasPan (e))
    {
        juce::StringArray pv;
        for (float v : e.pan) pv.add (juce::String (v, 3));
        x->setAttribute ("pan", pv.joinIntoString (" "));
    }
    for (int ki = 0; ki < kNumKnobs; ++ki)
        if (std::any_of (e.ac[ki], e.ac[ki] + kPanN, [] (float v) { return v != 0.f; }))
        {
            juce::StringArray av;
            for (float v : e.ac[ki]) av.add (juce::String (v, 3));
            x->setAttribute ("ac" + juce::String (ki), av.joinIntoString (" "));
        }
    for (const auto& sub : e.subs)
        writeEffect (x->createNewChildElement ("SUB"), sub);
}

static void writeFx (juce::XmlElement& xml, TrackState& t)
{
    for (const auto& e : *t.getEffects())
        writeEffect (xml.createNewChildElement ("FX"), e);
}

static Effect readEffect (const juce::XmlElement& x, int ver)
{
    const int type = juce::jlimit (0, (int) NumFx - 1, x.getIntAttribute ("type"));
    const auto& fi = fxInfo (type);
    Effect e = makeEffect (type, x.getDoubleAttribute ("start"));
    e.length = juce::jlimit (0.05, fi.maxLen, x.getDoubleAttribute ("length", e.length));
    e.p[0] = juce::jlimit (fi.p[0].mn, fi.p[0].mx, (float) x.getDoubleAttribute ("p0", e.p[0]));
    e.p[1] = juce::jlimit (fi.p[1].mn, fi.p[1].mx, (float) x.getDoubleAttribute ("p1", e.p[1]));
    e.p[2] = juce::jlimit (fi.p[2].mn, fi.p[2].mx, (float) x.getDoubleAttribute ("p2", e.p[2]));
    e.div = juce::jlimit (0, kNumBasicNotes - 1, x.getIntAttribute ("div", e.div));
    e.muted = x.getBoolAttribute ("mute", false);
    e.fan = type == Fan || x.getBoolAttribute ("fan", false);
    e.fanDiv = juce::jlimit (0, kNumNotes - 1, x.getIntAttribute ("fdiv", e.fanDiv));
    e.fanDepth = juce::jlimit (0.f, 1.f, (float) x.getDoubleAttribute ("fdepth", e.fanDepth));
    e.fadeIn = juce::jlimit (0.0, e.length, x.getDoubleAttribute ("fin", 0.0));
    e.fadeOut = juce::jlimit (0.0, e.length - e.fadeIn, x.getDoubleAttribute ("fout", 0.0));
    e.fadeInC = juce::jlimit (-1.f, 1.f, (float) x.getDoubleAttribute ("finc", 0.0));
    e.fadeOutC = juce::jlimit (-1.f, 1.f, (float) x.getDoubleAttribute ("foutc", 0.0));
    const auto pv = juce::StringArray::fromTokens (x.getStringAttribute ("pan"), false);
    for (int i = 0; i < kPanN && i < pv.size(); ++i) e.pan[i] = juce::jlimit (-1.f, 1.f, pv[i].getFloatValue());
    e.panPos = juce::jlimit (-1.f, 1.f, (float) x.getDoubleAttribute ("ppos", 0.0));
    e.dark = x.getBoolAttribute ("dark", false);
    e.wet = juce::jlimit (0.f, 1.f, (float) x.getDoubleAttribute ("wet", 1.0));
    e.pingPong = x.getBoolAttribute ("pp", false);
    e.mode = juce::jlimit (0, 3, x.getIntAttribute ("mode", 0));
    e.tail = juce::jlimit (0.f, 1.f, (float) x.getDoubleAttribute ("tail", 0.5));
    e.rnd = juce::jlimit (0.f, 1.f, (float) x.getDoubleAttribute ("rnd", 0.3));
    const int scl = x.getIntAttribute ("scl", 24);   // eski projeler: 24 = AUTO
    e.scaleAuto = x.getBoolAttribute ("sauto", scl >= 24);
    e.scale = scl >= 24 ? 0 : juce::jlimit (0, 23, scl);
    e.fanSmooth = juce::jlimit (0.f, 300.f, (float) x.getDoubleAttribute ("fsm", 2.0));
    e.reverb = juce::jlimit (0.f, 1.f, (float) x.getDoubleAttribute ("rv", 0.0));
    const auto wv = juce::StringArray::fromTokens (x.getStringAttribute ("wcv"), false);
    for (int i = 0; i < kPanN && i < wv.size(); ++i) e.wc[i] = juce::jlimit (-1.f, 1.f, wv[i].getFloatValue());
    const auto lv = juce::StringArray::fromTokens (x.getStringAttribute ("lvl"), false);
    for (int i = 0; i < kPanN && i < lv.size(); ++i) e.lvl[i] = juce::jlimit (-1.f, 1.f, lv[i].getFloatValue());
    for (int ki = 0; ki < kNumKnobs; ++ki)
    {
        const auto av = juce::StringArray::fromTokens (x.getStringAttribute ("ac" + juce::String (ki)), false);
        for (int i = 0; i < kPanN && i < av.size(); ++i) e.ac[ki][i] = juce::jlimit (-1.f, 1.f, av[i].getFloatValue());
    }
    if (type == Fan && ver < 4) e.p[0] = fi.p[0].def;        // eski Fan'ın Seviye'si yoktu
    if (type == TapeStop && ver < 4) e.p[1] = fi.p[1].def;   // eski "Bitiş" artık geri açılma süresi
    if (type == Stutter && ver < 2)   // eski stutter: p0 BPM'di, div 1/4-1/8-1/16 idi
    {
        static const int oldDiv[3] = { 1, 3, 5 };
        e.p[0] = fi.p[0].def;
        e.div = oldDiv[juce::jlimit (0, 2, x.getIntAttribute ("div", 1))];
    }
    for (auto* sx : x.getChildWithTagNameIterator ("SUB"))
        if (sx->getIntAttribute ("type") != Fan) e.subs.push_back (readEffect (*sx, ver));
    return e;
}

static std::vector<Effect> readFx (const juce::XmlElement& xml, int ver)
{
    std::vector<Effect> v;
    for (auto* x : xml.getChildWithTagNameIterator ("FX"))
        v.push_back (readEffect (*x, ver));
    return v;
}

void MadenciProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml ("MADENCI");
    xml.setAttribute ("ver", 5);
    xml.setAttribute ("name", state->name);
    xml.setAttribute ("ord", state->order.load());
    xml.setAttribute ("midiOut", HostSeek::get().current());
    xml.setAttribute ("bpm", state->hostBpm.load());
    {
        const juce::ScopedLock l (workLock);
        xml.setAttribute ("trackId", state->trackId);
    }
    xml.setAttribute ("view", state->ui.viewStart);
    xml.setAttribute ("pps", state->ui.pps);
    auto list = state->getEffects();
    int sel = -1;
    for (size_t i = 0; i < list->size(); ++i)
        if ((*list)[i].id == state->ui.selId && state->ui.selTrack.lock() == state) sel = (int) i;
    xml.setAttribute ("sel", sel);
    writeFx (xml, *state);

    for (int i = 1; i <= kAux; ++i)   // bus girişi lane'leri: etkin olanlar ya da efekti olanlar saklanır
    {
        auto& st = *lanes[i]->state;
        if (! lanes[i]->active && st.getEffects()->empty()) continue;
        auto* x = xml.createNewChildElement ("LANE");
        x->setAttribute ("idx", i);
        x->setAttribute ("name", st.name);
        x->setAttribute ("ord", st.order.load());
        {
            const juce::ScopedLock l (workLock);
            x->setAttribute ("trackId", st.trackId);
        }
        writeFx (*x, st);
    }
    copyXmlToBinary (xml, dest);
}

void MadenciProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName ("MADENCI")) return;

    const int ver = xml->getIntAttribute ("ver", 1);
    if (! hostNamed) state->name = xml->getStringAttribute ("name", state->name);   // host track adını verdiyse o geçerli
    Registry::get().setOrder (*state, xml->getIntAttribute ("ord", state->order.load()));
    if (state->hostBpm.load() <= 0.0) state->hostBpm = xml->getDoubleAttribute ("bpm", 0.0);
    if (! HostSeek::get().isOpen())
    {
        const auto m = xml->getStringAttribute ("midiOut");
        if (m.isNotEmpty()) HostSeek::get().open (m);
    }

    auto restoreId = [this] (TrackState& t, juce::String id)
    {
        if (id.isEmpty()) return;
        const juce::ScopedLock l (workLock);
        loadCache (t, id);   // waveform + kaynak ses geri gelir, hazırlıklar worker tarafından yeniden üretilir
        for (auto& o : Registry::get().list (true))
            if (o.get() != &t && o->trackId == id) { t.dirty = true; return; }   // kopyalanmış track: kendi yeni id'siyle kaydedilir
        t.trackId = id;
    };
    restoreId (*state, xml->getStringAttribute ("trackId"));

    auto v = readFx (*xml, ver);
    const int sel = xml->getIntAttribute ("sel", -1);
    state->ui.viewStart = juce::jmax (0.0, xml->getDoubleAttribute ("view", 0.0));
    state->ui.pps = juce::jlimit (2.0, 1500.0, xml->getDoubleAttribute ("pps", 80.0));
    state->ui.selTrack = state;
    state->ui.selId = sel >= 0 && sel < (int) v.size() ? v[(size_t) sel].id : -1;
    state->setEffectsSilent (std::move (v));

    for (auto* x : xml->getChildWithTagNameIterator ("LANE"))
    {
        const int i = x->getIntAttribute ("idx");
        if (i < 1 || i > kAux) continue;
        auto& st = *lanes[i]->state;
        st.name = x->getStringAttribute ("name", st.name);
        Registry::get().setOrder (st, x->getIntAttribute ("ord", st.order.load()));
        restoreId (st, x->getStringAttribute ("trackId"));
        st.setEffectsSilent (readFx (*x, ver));
    }
    worker.notify();
    FxHistory::get().clear();   // yüklenen durum eski anlık görüntülerle uyuşmaz
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MadenciProcessor(); }