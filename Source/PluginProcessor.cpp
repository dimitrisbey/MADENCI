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
    for (int i = 0; i <= kAux; ++i)
    {
        lanes[i] = std::make_unique<Lane>();
        auto& L = *lanes[i];
        L.plays.reserve (256);
        if (i == 0) { L.state = state; L.active = true; }
        else
        {
            L.state = std::make_shared<TrackState>();
            L.state->parent = state;
            L.state->hidden = true;   // bus girişi bağlanınca görünür
            Registry::get().add (L.state, "Kanal " + juce::String (i));
        }
        L.fx = L.state->getEffects();
    }
    worker.startThread();
}

MadenciProcessor::~MadenciProcessor()
{
    for (auto& L : lanes) L->state->alive = false;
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
    for (auto& L : lanes) for (auto& p : L->ps) p.buf.assign (16384, 0.f);
    setLatencySamples (0);
    resetDsp();
    hasExpected = false;
}

void MadenciProcessor::resetDsp()
{
    for (auto& L : lanes)
    {
        for (auto& p : L->ps) p.reset();
        L->thickId = -1;
    }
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
            for (auto& L : lanes) if (L->active) refreshPreps (*L);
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
        t.wait (25);
    }
}

// Efektleri hazır olanlarla karşılaştırır. Kaynak tam yakalandıysa (sayfa sayfa) ve hazırlık eskiyse (konum / uzunluk / oda / not / tekrar / BPM değişti
// ya da bölgenin kaynağı yeniden çalındı) yeniden üretir. Eskimiş hazırlık listede kalabilir ama audio thread Key eşleşmedikçe onu çalmaz.
void MadenciProcessor::refreshPreps (Lane& L)
{
    auto& st = *L.state;
    const auto effects = st.getEffects();
    std::shared_ptr<const PrepSet> cur;
    { const juce::SpinLock::ScopedLockType l (L.swLock); cur = L.swPub; }

    const int tick = L.refreshTick.load();
    const bool force = tick != L.lastTick;
    L.lastTick = tick;
    const double bpm = effBpm (st.hostBpm.load());

    PrepSet next;
    bool changed = false;
    for (const auto& e : *effects)
    {
        if (e.type != ReverseReverb && e.type != Stutter) continue;
        const auto k = keyOf (e, bpm);
        std::shared_ptr<const Prep> p;
        for (const auto& w : *cur) if (w->id == e.id) p = w;
        if ((p == nullptr || ! (p->key == k) || force) && k.n > 0 && st.captured (k.s, k.n))
            if (auto n = e.type == ReverseReverb ? renderSwell (L, e, k) : renderStutter (L, e, k)) { p = n; changed = true; }
        if (p != nullptr) next.push_back (p);
        st.setReady (e.id, p != nullptr && p->key == k);
    }
    for (const auto& w : *cur)   // silinen efektler
        if (std::none_of (next.begin(), next.end(), [&] (const auto& n) { return n->id == w->id; }))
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
    if (L.retired.size() > 4) L.retired.erase (L.retired.begin());
}

// Reverse reverb: bölgenin ilk T örneğini ters çevir -> reverb -> tekrar ters çevir.
// Sonuç bölge başlangıcından önce biter (swell): t0 = start - T, uzunluk 2T. Çalma sırasında gecikmesiz okunur.
std::shared_ptr<const MadenciProcessor::Prep> MadenciProcessor::renderSwell (Lane& L, const Effect& e, const Key& k)
{
    const auto T = k.n;
    const int total = (int) (T * 2);
    std::vector<float> src ((size_t) T);
    if (! L.state->readAudio (k.s, T, src.data())) return nullptr;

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
std::shared_ptr<const MadenciProcessor::Prep> MadenciProcessor::renderStutter (Lane& L, const Effect& e, const Key& k)
{
    const auto n = k.n;
    const auto slice = (juce::int64) std::llround (stutterSlice (k.div, k.bpm) * sr);
    const int reps = (int) k.a;
    std::vector<float> src ((size_t) n);
    if (n <= 0 || n > slice || ! L.state->readAudio (k.s, n, src.data())) return nullptr;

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
    const int n = buffer.getNumSamples(), mainCh = getChannelCountOfBus (false, 0);
    if (mainCh < 1 || buffer.getNumChannels() < 1) return;   // ek giriş kanalları (bus lane'leri) buffer'da ana kanallardan sonra gelir: dokunma

    const auto nowMs = juce::Time::getMillisecondCounter();
    for (int i = 0; i <= kAux; ++i)
    {
        auto& L = *lanes[i];
        if (i > 0)
        {
            L.nCh = getChannelCountOfBus (true, i);
            L.firstCh = L.nCh > 0 ? getChannelIndexInProcessBlockBuffer (true, i, 0) : 0;
            L.active = L.nCh > 0;
            L.state->hidden = L.nCh <= 0;
        }
        if (! L.active) continue;
        L.state->blockMs = nowMs;
        L.state->tryGetEffects (L.fx);
        { const juce::SpinLock::ScopedTryLockType l (L.swLock); if (l.isLocked()) L.swCur = L.swPub; }
    }

    bool playing = true, havePos = false;
    juce::int64 pos = internalPos;
    if (auto* ph = getPlayHead())
        if (auto info = ph->getPosition())
        {
            playing = info->getIsPlaying();
            if (auto t = info->getTimeInSamples()) { pos = *t; havePos = true; }
            if (auto b = info->getBpm()) { bpmHost = std::round (*b * 100.0) / 100.0; for (auto& L : lanes) L->state->hostBpm = bpmHost; }   // 0.01'e yuvarla: float gürültüsü hazırlıkları geçersiz kılmasın
        }
    if (! havePos) internalPos += n;

    for (auto& L : lanes) if (L->active) L->state->playing = playing;
    if (! playing) { hasExpected = false; return; }   // durunca dry geçir

    lastPlayMs = juce::Time::getMillisecondCounter();
    if (! hasExpected || pos != expectedPos)   // seek / loop: yeni oynatma parçası
    {
        resetDsp(); runStart = pos;
        for (auto& L : lanes) L->curBucket = -1;
    }
    expectedPos = pos + n;
    hasExpected = true;
    playPos = pos;
    const double wall = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const double bpm = effBpm (lanes[0]->state->hostBpm.load());
    const bool calib = lanes[0]->state->calib.load();

    float* o0 = buffer.getWritePointer (0);
    float* o1 = mainCh > 1 ? buffer.getWritePointer (1) : nullptr;

    // Lane 0 yerinde (dry = giriş) işlenir, ek lane'ler (bus kanalları) kendi girişlerinden okuyup çıkışa efekt EKLER.
    for (int li = 0; li <= kAux; ++li)
    {
        auto& L = *lanes[li];
        if (! L.active) continue;
        auto& st = *L.state;
        st.dirty = true;
        st.playTime = (double) pos / sr;
        st.playWall = wall;

        // Bu blokta çalınacak hazır swell / stutter'lar. Efektle birebir eşleşmeyen (eski) hazırlık çalınmaz.
        L.plays.clear();
        bool endsHere = false;
        for (const auto& e : *L.fx)
        {
            if ((e.type != ReverseReverb && e.type != Stutter)) continue;
            const auto k = keyOf (e, bpm);
            const auto last = k.s + k.n - 1;
            if (k.n > 0 && last >= pos && last < pos + n) endsHere = true;   // kaynak şimdi çalındı -> blok sonunda yenile
            for (const auto& p : *L.swCur)
                if (p->id == e.id)
                {
                    if (! e.muted && p->key == k && L.plays.size() < L.plays.capacity()) L.plays.push_back ({ p.get(), e.p[1] });
                    break;
                }
        }

        const float* i0 = li == 0 ? o0 : buffer.getReadPointer (L.firstCh);
        const float* i1 = li == 0 ? (o1 != nullptr ? o1 : o0) : (L.nCh > 1 ? buffer.getReadPointer (L.firstCh + 1) : i0);

        for (int i = 0; i < n; ++i)
        {
            const juce::int64 tin = pos + i;
            const float in[2] = { i0[i], i1[i] };

            if (tin >= 0)
            {
                // waveform: dilim = 1/200 sn, tam bölme (örnek hızından bağımsız, zamanla kayma yok). Sessiz dilimler kaydedilmez.
                const auto b = tin * TrackState::kPerSec / srI;
                if (b < TrackState::kBuckets)
                {
                    if (b != L.curBucket) { L.curPeak = L.curBucket < 0 ? juce::jmax (0.f, st.peaks[(size_t) b].load (std::memory_order_relaxed)) : 0.f; L.curBucket = b; }
                    L.curPeak = juce::jmax (L.curPeak, std::abs (in[0]), std::abs (in[1]));
                    if (L.curPeak > kSilence) st.peaks[(size_t) b].store (L.curPeak, std::memory_order_relaxed);
                }
                st.putAudio (tin, 0.5f * (in[0] + in[1]));   // swell / stutter kaynağı + diske yazılacak önbellek
                if ((tin & 255) == 255 && tin - runStart >= 255) st.markPage (tin);   // sayfa baştan sona bu oynatmada yazıldı
            }

            float add[2] = { 0.f, 0.f };
            for (const auto& pl : L.plays)
            {
                const auto k = tin - pl.p->t0;
                if (k >= 0 && k < (juce::int64) pl.p->d[0].size())
                    for (int c = 0; c < 2; ++c) add[c] += pl.p->d[c][(size_t) k] * pl.gain;
            }

            const double tt = (double) tin / sr;
            bool tAct = false;
            for (const auto& e : *L.fx)
            {
                if (e.type != Thick || e.muted || tt < e.start || tt >= e.start + e.length) continue;
                tAct = true;
                if (e.id != L.thickId) { L.thickId = e.id; L.ps[0].reset(); L.ps[1].reset(); }
                const float ratio = std::pow (2.f, e.p[0] / 12.f);
                for (int c = 0; c < 2; ++c) add[c] += L.ps[c].process (in[c], ratio, (float) (0.05 * sr)) * e.p[1];
            }
            if (! tAct) L.thickId = -1;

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
        if (endsHere) ++L.refreshTick;
    }

    if (silentNow()) for (int c = 0; c < mainCh; ++c) buffer.clear (c, 0, n);   // kaynak taraması: tarama sırasında vokal duyulmaz
}

juce::AudioProcessorEditor* MadenciProcessor::createEditor() { return new MadenciEditor (*this); }

static void writeFx (juce::XmlElement& xml, TrackState& t)
{
    for (const auto& e : *t.getEffects())
    {
        auto* x = xml.createNewChildElement ("FX");
        x->setAttribute ("type", e.type);
        x->setAttribute ("start", e.start);
        x->setAttribute ("length", e.length);
        x->setAttribute ("p0", (double) e.p[0]);
        x->setAttribute ("p1", (double) e.p[1]);
        x->setAttribute ("div", e.div);
        x->setAttribute ("mute", e.muted);
    }
}

static std::vector<Effect> readFx (const juce::XmlElement& xml, int ver)
{
    std::vector<Effect> v;
    for (auto* x : xml.getChildWithTagNameIterator ("FX"))
    {
        const int type = juce::jlimit (0, (int) NumFx - 1, x->getIntAttribute ("type"));
        const auto& fi = fxInfo (type);
        Effect e = makeEffect (type, x->getDoubleAttribute ("start"));
        e.length = juce::jlimit (0.05, fi.maxLen, x->getDoubleAttribute ("length", e.length));
        e.p[0] = juce::jlimit (fi.p[0].mn, fi.p[0].mx, (float) x->getDoubleAttribute ("p0", e.p[0]));
        e.p[1] = juce::jlimit (fi.p[1].mn, fi.p[1].mx, (float) x->getDoubleAttribute ("p1", e.p[1]));
        e.div = juce::jlimit (0, kNumNotes - 1, x->getIntAttribute ("div", e.div));
        e.muted = x->getBoolAttribute ("mute", false);
        if (type == Stutter && ver < 2)   // eski stutter: p0 BPM'di, div 1/4-1/8-1/16 idi
        {
            static const int oldDiv[3] = { 1, 3, 5 };
            e.p[0] = fi.p[0].def;
            e.div = oldDiv[juce::jlimit (0, 2, x->getIntAttribute ("div", 1))];
        }
        v.push_back (e);
    }
    return v;
}

void MadenciProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml ("MADENCI");
    xml.setAttribute ("ver", 3);
    xml.setAttribute ("name", state->name);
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
    state->name = xml->getStringAttribute ("name", state->name);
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
    state->setEffects (std::move (v));

    for (auto* x : xml->getChildWithTagNameIterator ("LANE"))
    {
        const int i = x->getIntAttribute ("idx");
        if (i < 1 || i > kAux) continue;
        auto& st = *lanes[i]->state;
        st.name = x->getStringAttribute ("name", st.name);
        restoreId (st, x->getStringAttribute ("trackId"));
        st.setEffects (readFx (*x, ver));
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MadenciProcessor(); }
