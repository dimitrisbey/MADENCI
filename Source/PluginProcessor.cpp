#include "PluginProcessor.h"
#include "PluginEditor.h"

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
            if (ci < 0 || ci >= TrackState::kChunks || t.chunk (ci, false) != nullptr) continue;
            auto* dst = t.chunk (ci, true);
            std::memcpy (dst->d, c->d, sizeof (dst->d));
            for (int i = 0; i < kPages; ++i) dst->full[i].store (fl[i]);
        }
    }

    f.setLastModificationTime (juce::Time::getCurrentTime());   // eski önbellekleri temizle (120 gün dokunulmayan)
    for (auto& o : cacheDir().findChildFiles (juce::File::findFiles, false, "*.mdc"))
        if (o.getLastModificationTime() < juce::Time::getCurrentTime() - juce::RelativeTime::days (120)) o.deleteFile();
}

MadenciProcessor::MadenciProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      state (std::make_shared<TrackState>())
{
    Registry::get().add (state);
    fx = state->getEffects();
    plays.reserve (256);
    worker.startThread();
}

MadenciProcessor::~MadenciProcessor()
{
    HostSeek::get().unbind (getDocumentController());
    state->alive = false;
    worker.stopThread (3000);
    if (state->dirty.load()) saveCache (*state);
}

bool MadenciProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto o = l.getMainOutputChannelSet();
    return (o == juce::AudioChannelSet::stereo() || o == juce::AudioChannelSet::mono()) && o == l.getMainInputChannelSet();
}

void MadenciProcessor::prepareToPlay (double sampleRate, int)
{
    {
        const juce::ScopedLock l (workLock);
        sr = sampleRate;
        srI = juce::jmax<juce::int64> (1, std::llround (sr));
        state->setAudioRate (sr);
    }
    clickLen = (int) (0.006 * sr);
    for (int c = 0; c < 2; ++c) ps[c].buf.assign (16384, 0.f);
    setLatencySamples (0);
    resetDsp();
    hasExpected = false;
}

void MadenciProcessor::resetDsp()
{
    for (auto& p : ps) p.reset();
    thickId = -1;
}

MadenciProcessor::Key MadenciProcessor::keyOf (const Effect& e, double bpm) const
{
    Key k;
    k.type = e.type;
    k.s = (juce::int64) std::llround (e.start * sr);
    k.n = (juce::int64) std::llround (srcSeconds (e, bpm) * sr);
    if (e.type == ReverseReverb) k.a = e.p[0];
    else { k.a = (float) stutterReps (e, bpm); k.div = e.div; k.bpm = bpm; }
    return k;
}

void MadenciProcessor::work (juce::Thread& t)
{
    while (! t.threadShouldExit())
    {
        {
            const juce::ScopedLock l (workLock);
            refreshPreps();
            const auto now = juce::Time::getMillisecondCounter();
            if (now - lastPlayMs.load() < 500)   // çalarken önümüzdeki parçaları önceden ayır: audio thread'de new olmasın
            {
                const auto ci = playPos.load() >> TrackState::kChunkBits;
                for (juce::int64 k = 0; k < 3; ++k) state->chunk (ci + k, true);
            }
            else if (state->dirty.load() && now - lastPlayMs.load() > 2000) saveCache (*state);
        }
        t.wait (25);
    }
}

// Efektleri hazır olanlarla karşılaştırır. Kaynak tam yakalandıysa (sayfa sayfa) ve hazırlık eskiyse (konum / uzunluk / oda / not / tekrar / BPM değişti
// ya da bölgenin kaynağı yeniden çalındı) yeniden üretir. Eskimiş hazırlık listede kalabilir ama audio thread Key eşleşmedikçe onu çalmaz.
void MadenciProcessor::refreshPreps()
{
    const auto effects = state->getEffects();
    std::shared_ptr<const PrepSet> cur;
    { const juce::SpinLock::ScopedLockType l (swLock); cur = swPub; }

    const int tick = refreshTick.load();
    const bool force = tick != lastTick;
    lastTick = tick;
    const double bpm = effBpm (state->hostBpm.load());

    PrepSet next;
    bool changed = false;
    for (const auto& e : *effects)
    {
        if (e.type != ReverseReverb && e.type != Stutter) continue;
        const auto k = keyOf (e, bpm);
        std::shared_ptr<const Prep> p;
        for (const auto& w : *cur) if (w->id == e.id) p = w;
        if ((p == nullptr || ! (p->key == k) || force) && k.n > 0 && state->captured (k.s, k.n))
            if (auto n = e.type == ReverseReverb ? renderSwell (e, k) : renderStutter (e, k)) { p = n; changed = true; }
        if (p != nullptr) next.push_back (p);
        state->setReady (e.id, p != nullptr && p->key == k);
    }
    for (const auto& w : *cur)   // silinen efektler
        if (std::none_of (next.begin(), next.end(), [&] (const auto& n) { return n->id == w->id; }))
        {
            state->setReady (w->id, false);
            changed = true;
        }
    if (! changed) return;

    auto pub = std::make_shared<const PrepSet> (std::move (next));
    {
        const juce::SpinLock::ScopedLockType l (swLock);
        swPub = pub;
    }
    retired.push_back (cur);
    if (retired.size() > 4) retired.erase (retired.begin());
}

// Reverse reverb: bölgenin ilk T örneğini ters çevir -> reverb -> tekrar ters çevir.
// Sonuç bölge başlangıcından önce biter (swell): t0 = start - T, uzunluk 2T. Çalma sırasında gecikmesiz okunur.
std::shared_ptr<const MadenciProcessor::Prep> MadenciProcessor::renderSwell (const Effect& e, const Key& k)
{
    const auto T = k.n;
    const int total = (int) (T * 2);
    std::vector<float> src ((size_t) T);
    if (! state->readAudio (k.s, T, src.data())) return nullptr;

    auto sw = std::make_shared<Prep>();
    sw->id = e.id; sw->key = k; sw->t0 = k.s - T;

    std::vector<float> l ((size_t) total, 0.f);
    for (int i = 0; i < T; ++i) l[(size_t) i] = src[(size_t) (T - 1 - i)];
    auto r = l;

    juce::Reverb reverb;
    reverb.setSampleRate (sr);
    juce::Reverb::Parameters p;
    p.roomSize = k.a; p.damping = 0.35f; p.wetLevel = 1.0f; p.dryLevel = 0.0f; p.width = 1.0f; p.freezeMode = 0.0f;
    reverb.setParameters (p);
    reverb.processStereo (l.data(), r.data(), total);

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
std::shared_ptr<const MadenciProcessor::Prep> MadenciProcessor::renderStutter (const Effect& e, const Key& k)
{
    const auto n = k.n;
    const auto slice = (juce::int64) std::llround (stutterSlice (k.div, k.bpm) * sr);
    const int reps = (int) k.a;
    std::vector<float> src ((size_t) n);
    if (n <= 0 || n > slice || ! state->readAudio (k.s, n, src.data())) return nullptr;

    auto p = std::make_shared<Prep>();
    p->id = e.id; p->key = k; p->t0 = k.s - slice * reps;
    std::vector<float> m ((size_t) (slice * reps), 0.f);
    const float fin = (float) juce::jmax (1.0, 0.001 * sr), fout = (float) juce::jmax (1.0, 0.004 * sr);   // vurgu korunur, kesim tıkırtısı olmaz
    for (int r = 0; r < reps; ++r)
        for (juce::int64 j = 0; j < n; ++j)
            m[(size_t) (r * slice + j)] = src[(size_t) j] * juce::jmin (1.f, (float) (j + 1) / fin) * juce::jmin (1.f, (float) (n - j) / fout);
    p->d[0] = m;
    p->d[1] = std::move (m);
    return p;
}

void MadenciProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples(), nch = buffer.getNumChannels();
    if (nch < 1) return;
    for (int c = 2; c < nch; ++c) buffer.clear (c, 0, n);

    state->blockMs = juce::Time::getMillisecondCounter();
    state->tryGetEffects (fx);
    { const juce::SpinLock::ScopedTryLockType l (swLock); if (l.isLocked()) swCur = swPub; }

    bool playing = true, havePos = false;
    juce::int64 pos = internalPos;
    if (auto* ph = getPlayHead())
        if (auto info = ph->getPosition())
        {
            playing = info->getIsPlaying();
            if (auto t = info->getTimeInSamples()) { pos = *t; havePos = true; }
            if (auto b = info->getBpm()) { bpmHost = std::round (*b * 100.0) / 100.0; state->hostBpm = bpmHost; }   // 0.01'e yuvarla: float gürültüsü hazırlıkları geçersiz kılmasın
        }
    if (! havePos) internalPos += n;

    state->playing = playing;
    if (! playing) { hasExpected = false; return; }   // durunca dry geçir

    lastPlayMs = juce::Time::getMillisecondCounter();
    state->dirty = true;

    if (! hasExpected || pos != expectedPos) { resetDsp(); runStart = pos; curBucket = -1; }   // seek / loop: yeni oynatma parçası
    expectedPos = pos + n;
    hasExpected = true;
    state->playTime = (double) pos / sr;
    state->playWall = juce::Time::getMillisecondCounterHiRes() * 0.001;
    playPos = pos;

    // Bu blokta çalınacak hazır swell / stutter'lar. Efektle birebir eşleşmeyen (eski) hazırlık çalınmaz.
    const double bpm = effBpm (state->hostBpm.load());
    plays.clear();
    bool endsHere = false;
    for (const auto& e : *fx)
    {
        if (e.type != ReverseReverb && e.type != Stutter) continue;
        const auto k = keyOf (e, bpm);
        const auto last = k.s + k.n - 1;
        if (k.n > 0 && last >= pos && last < pos + n) endsHere = true;   // kaynak şimdi çalındı -> blok sonunda yenile
        for (const auto& p : *swCur)
            if (p->id == e.id)
            {
                if (p->key == k && plays.size() < plays.capacity()) plays.push_back ({ p.get(), e.p[1] });
                break;
            }
    }

    float* ch0 = buffer.getWritePointer (0);
    float* ch1 = nch > 1 ? buffer.getWritePointer (1) : nullptr;
    const bool calib = state->calib.load();

    for (int i = 0; i < n; ++i)
    {
        const juce::int64 tin = pos + i;
        const float in[2] = { ch0[i], ch1 != nullptr ? ch1[i] : ch0[i] };

        if (tin >= 0)
        {
            // waveform: dilim = 1/200 sn, tam bölme (örnek hızından bağımsız, zamanla kayma yok)
            const auto b = tin * TrackState::kPerSec / srI;
            if (b < TrackState::kBuckets)
            {
                if (b != curBucket) { curPeak = curBucket < 0 ? juce::jmax (0.f, state->peaks[(size_t) b].load (std::memory_order_relaxed)) : 0.f; curBucket = b; }
                curPeak = juce::jmax (curPeak, std::abs (in[0]), std::abs (in[1]));
                state->peaks[(size_t) b].store (curPeak, std::memory_order_relaxed);
            }
            state->putAudio (tin, 0.5f * (in[0] + in[1]));   // swell / stutter kaynağı + diske yazılacak önbellek
            if ((tin & 255) == 255 && tin - runStart >= 255) state->markPage (tin);   // sayfa baştan sona bu oynatmada yazıldı
        }

        float out[2] = { in[0], in[1] };
        for (const auto& pl : plays)
        {
            const auto k = tin - pl.p->t0;
            if (k >= 0 && k < (juce::int64) pl.p->d[0].size())
                for (int c = 0; c < 2; ++c) out[c] += pl.p->d[c][(size_t) k] * pl.gain;
        }

        const double tt = (double) tin / sr;
        bool tAct = false;
        for (const auto& e : *fx)
        {
            if (e.type != Thick || tt < e.start || tt >= e.start + e.length) continue;
            tAct = true;
            if (e.id != thickId) { thickId = e.id; ps[0].reset(); ps[1].reset(); }
            const float ratio = std::pow (2.f, e.p[0] / 12.f);
            for (int c = 0; c < 2; ++c) out[c] += ps[c].process (in[c], ratio, (float) (0.05 * sr)) * e.p[1];
        }
        if (! tAct) thickId = -1;

        if (calib && tin >= 0)   // senkron kalibrasyonu: her tam saniyede kısa tık, arayüz de aynı anda yanıp söner
        {
            if (tin % srI == 0) clickLeft = clickLen;
            if (clickLeft > 0)
            {
                const float v = 0.5f * std::sin (juce::MathConstants<float>::twoPi * 1800.f * (float) (clickLen - clickLeft) / (float) sr) * (float) clickLeft / (float) clickLen;
                out[0] += v; out[1] += v; --clickLeft;
            }
        }

        ch0[i] = out[0];
        if (ch1 != nullptr) ch1[i] = out[1];
    }

    if (endsHere) ++refreshTick;
    if (silentNow()) buffer.clear();   // kaynak taraması: tarama sırasında vokal duyulmaz
}

juce::AudioProcessorEditor* MadenciProcessor::createEditor() { return new MadenciEditor (*this); }

void MadenciProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml ("MADENCI");
    xml.setAttribute ("ver", 2);
    xml.setAttribute ("name", state->name);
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
    for (const auto& e : *list)
    {
        auto* x = xml.createNewChildElement ("FX");
        x->setAttribute ("type", e.type);
        x->setAttribute ("start", e.start);
        x->setAttribute ("length", e.length);
        x->setAttribute ("p0", (double) e.p[0]);
        x->setAttribute ("p1", (double) e.p[1]);
        x->setAttribute ("div", e.div);
    }
    copyXmlToBinary (xml, dest);
}

void MadenciProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName ("MADENCI")) return;

    const int ver = xml->getIntAttribute ("ver", 1);
    state->name = xml->getStringAttribute ("name", state->name);
    if (state->hostBpm.load() <= 0.0) state->hostBpm = xml->getDoubleAttribute ("bpm", 0.0);

    auto id = xml->getStringAttribute ("trackId");
    if (id.isNotEmpty())
    {
        const juce::ScopedLock l (workLock);
        loadCache (*state, id);   // waveform + kaynak ses geri gelir, hazırlıklar worker tarafından yeniden üretilir
        for (auto& t : Registry::get().list())
            if (t != state && t->trackId == id) { id = {}; state->dirty = true; break; }   // kopyalanmış track: kendi yeni id'siyle kaydedilir
        if (id.isNotEmpty()) state->trackId = id;
    }

    std::vector<Effect> v;
    for (auto* x : xml->getChildWithTagNameIterator ("FX"))
    {
        const int type = juce::jlimit (0, (int) NumFx - 1, x->getIntAttribute ("type"));
        const auto& fi = fxInfo (type);
        Effect e = makeEffect (type, x->getDoubleAttribute ("start"));
        e.length = juce::jlimit (0.05, fi.maxLen, x->getDoubleAttribute ("length", e.length));
        e.p[0] = juce::jlimit (fi.p[0].mn, fi.p[0].mx, (float) x->getDoubleAttribute ("p0", e.p[0]));
        e.p[1] = juce::jlimit (fi.p[1].mn, fi.p[1].mx, (float) x->getDoubleAttribute ("p1", e.p[1]));
        e.div = juce::jlimit (0, kNumNotes - 1, x->getIntAttribute ("div", e.div));
        if (type == Stutter && ver < 2)   // eski stutter: p0 BPM'di, div 1/4-1/8-1/16 idi
        {
            static const int oldDiv[3] = { 1, 3, 5 };
            e.p[0] = fi.p[0].def;
            e.div = oldDiv[juce::jlimit (0, 2, x->getIntAttribute ("div", 1))];
        }
        v.push_back (e);
    }

    const int sel = xml->getIntAttribute ("sel", -1);
    state->ui.viewStart = juce::jmax (0.0, xml->getDoubleAttribute ("view", 0.0));
    state->ui.pps = juce::jlimit (2.0, 1500.0, xml->getDoubleAttribute ("pps", 80.0));
    state->ui.selTrack = state;
    state->ui.selId = sel >= 0 && sel < (int) v.size() ? v[(size_t) sel].id : -1;
    state->setEffects (std::move (v));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MadenciProcessor(); }

// ARA2: ses işleme / analiz yok, doküman controller yalnızca host'un playback controller'ına erişim için; arşiv boş.
struct MadenciARA : juce::ARADocumentControllerSpecialisation
{
    using ARADocumentControllerSpecialisation::ARADocumentControllerSpecialisation;
    bool doRestoreObjectsFromStream (juce::ARAInputStream&, const juce::ARARestoreObjectsFilter*) override { return true; }
    bool doStoreObjectsToStream (juce::ARAOutputStream&, const juce::ARAStoreObjectsFilter*) override { return true; }
};
const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory() { return juce::ARADocumentControllerSpecialisation::createARAFactory<MadenciARA>(); }
