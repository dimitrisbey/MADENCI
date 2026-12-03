#include "PluginProcessor.h"
#include "PluginEditor.h"

static constexpr int kMagic = 0x3143444d;   // "MDC1"
static juce::File cacheFile (const juce::String& id) { return cacheDir().getChildFile (id + ".mdc"); }

// Peaks + kaynak ses -> disk. Sadece çalma durunca / kapanırken çağrılır.
static void saveCache (TrackState& t)
{
    const auto f = cacheFile (t.trackId);
    f.getParentDirectory().createDirectory();
    t.dirty = false;
    std::vector<std::pair<int, std::int16_t*>> chunks;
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
        for (auto& c : chunks) { o.writeInt (c.first); o.write (c.second, TrackState::kChunk * sizeof (std::int16_t)); }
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

    if (t.audioSr == 0.0 || t.audioSr == fsr)   // farklı sample rate'in sesi kullanılmaz, waveform yine de kalır
    {
        t.audioSr = fsr;
        const int count = in.readInt(), bytes = TrackState::kChunk * (int) sizeof (std::int16_t);
        std::vector<std::int16_t> buf ((size_t) TrackState::kChunk);
        for (int k = 0; k < count; ++k)
        {
            const int ci = in.readInt();
            if (in.read (buf.data(), bytes) != bytes) break;
            if (ci >= 0 && ci < TrackState::kChunks && t.chunk (ci, false) == nullptr)
                std::memcpy (t.chunk (ci, true), buf.data(), (size_t) bytes);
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
    worker.startThread();
}

MadenciProcessor::~MadenciProcessor()
{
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
        spb = juce::jmax<juce::int64> (1, std::llround (sr * TrackState::kBucketSec));
        state->setAudioRate (sr);
    }
    for (int c = 0; c < 2; ++c)
    {
        sbuf[c].assign ((size_t) (2.0 * sr) + 16, 0.f);   // en uzun dilim: 40 BPM'de 1/4 = 1.5 sn
        ps[c].buf.assign (16384, 0.f);
    }
    setLatencySamples (0);
    resetDsp();
    hasExpected = false;
}

void MadenciProcessor::resetDsp()
{
    for (auto& p : ps) p.reset();
    stutId = thickId = -1;
}

static juce::int64 startSamples (const Effect& e, double sr) { return (juce::int64) std::llround (e.start * sr); }
static juce::int64 lenSamples   (const Effect& e, double sr) { return (juce::int64) std::llround (juce::jmin (e.length, 0.9) * sr); }

void MadenciProcessor::work (juce::Thread& t)
{
    while (! t.threadShouldExit())
    {
        {
            const juce::ScopedLock l (workLock);
            refreshSwells();
            if (state->dirty.load() && juce::Time::getMillisecondCounter() - lastPlayMs.load() > 2000) saveCache (*state);
        }
        t.wait (100);
    }
}

// Efektlerle swell'leri karşılaştırır; eskiyen (taşınan / uzunluğu / odası değişen) veya bir bölge geçişinden sonra
// yenilenmesi gereken swell'leri önbellekteki sesten yeniden üretir. Kaynak hiç duyulmadıysa eski swell (varsa) kalır.
void MadenciProcessor::refreshSwells()
{
    const auto effects = state->getEffects();
    std::shared_ptr<const SwellSet> cur;
    { const juce::SpinLock::ScopedLockType l (swLock); cur = swPub; }

    const int tick = refreshTick.load();
    const bool force = tick != lastTick;
    lastTick = tick;

    SwellSet next;
    bool changed = false;
    for (const auto& e : *effects)
    {
        if (e.type != ReverseReverb) continue;
        const auto s = startSamples (e, sr), T = lenSamples (e, sr);
        std::shared_ptr<const Swell> sw;
        for (const auto& w : *cur) if (w->id == e.id) sw = w;
        const bool stale = sw == nullptr || sw->start != s || sw->len != T || sw->room != e.p[0] || force;
        if (stale && T > 0 && state->heard (s, T, spb))
            if (auto n = renderSwell (e, s, T)) { sw = n; changed = true; }
        if (sw != nullptr) { next.push_back (sw); state->setReady (e.id, true); }
        else state->setReady (e.id, false);
    }
    for (const auto& w : *cur)   // silinen efektler
    {
        const bool alive = std::any_of (next.begin(), next.end(), [&] (const auto& n) { return n->id == w->id; });
        if (! alive) { state->setReady (w->id, false); changed = true; }
    }
    if (! changed) return;

    auto pub = std::make_shared<const SwellSet> (std::move (next));
    {
        const juce::SpinLock::ScopedLockType l (swLock);
        swPub = pub;
    }
    retired.push_back (cur);
    if (retired.size() > 4) retired.erase (retired.begin());
}

// Reverse reverb: bölgenin ilk 'len' örneğini ters çevir -> reverb -> tekrar ters çevir.
// Sonuç bölge başlangıcından önce biter (swell). Çalma sırasında gecikmesiz okunur.
std::shared_ptr<const MadenciProcessor::Swell> MadenciProcessor::renderSwell (const Effect& e, juce::int64 s, juce::int64 T)
{
    const int total = (int) (T * 2);
    std::vector<float> src ((size_t) T);
    if (! state->readAudio (s, T, src.data())) return nullptr;

    auto sw = std::make_shared<Swell>();
    sw->id = e.id; sw->start = s; sw->len = T; sw->room = e.p[0];

    std::vector<float> l ((size_t) total, 0.f);
    for (int k = 0; k < T; ++k) l[(size_t) k] = src[(size_t) (T - 1 - k)];
    auto r = l;

    juce::Reverb reverb;
    reverb.setSampleRate (sr);
    juce::Reverb::Parameters p;
    p.roomSize = e.p[0]; p.damping = 0.35f; p.wetLevel = 1.0f; p.dryLevel = 0.0f; p.width = 1.0f; p.freezeMode = 0.0f;
    reverb.setParameters (p);
    reverb.processStereo (l.data(), r.data(), total);

    const float fade = (float) (0.03 * sr);   // başta/sonda tıkırtıyı önler
    for (auto& v : sw->sw) v.resize ((size_t) total);
    for (int m = 0; m < total; ++m)
    {
        const float g = juce::jmin (1.f, (float) m / fade) * juce::jmin (1.f, (float) (total - 1 - m) / (fade * 0.33f));
        sw->sw[0][(size_t) m] = l[(size_t) (total - 1 - m)] * g;
        sw->sw[1][(size_t) m] = r[(size_t) (total - 1 - m)] * g;
    }
    return sw;
}

void MadenciProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples(), nch = buffer.getNumChannels();
    if (nch < 1) return;
    for (int c = 2; c < nch; ++c) buffer.clear (c, 0, n);

    state->tryGetEffects (fx);
    { const juce::SpinLock::ScopedTryLockType l (swLock); if (l.isLocked()) swCur = swPub; }

    bool playing = true, havePos = false;
    juce::int64 pos = internalPos;
    if (auto* ph = getPlayHead())
        if (auto info = ph->getPosition())
        {
            playing = info->getIsPlaying();
            if (auto t = info->getTimeInSamples()) { pos = *t; havePos = true; }
            if (auto b = info->getBpm()) { bpmHost = *b; state->hostBpm = *b; }
        }
    if (! havePos) internalPos += n;

    state->playing = playing;
    if (! playing) { hasExpected = false; return; }   // durunca dry geçir

    lastPlayMs = juce::Time::getMillisecondCounter();
    state->dirty = true;

    if (! hasExpected || pos != expectedPos) resetDsp();   // seek / loop
    expectedPos = pos + n;
    hasExpected = true;
    state->playTime = (double) pos / sr;

    float* ch0 = buffer.getWritePointer (0);
    float* ch1 = nch > 1 ? buffer.getWritePointer (1) : nullptr;

    for (int i = 0; i < n; ++i)
    {
        const juce::int64 tin = pos + i;
        const float in[2] = { ch0[i], ch1 != nullptr ? ch1[i] : ch0[i] };

        // waveform peak
        if (tin >= 0 && tin / spb < TrackState::kBuckets)
        {
            auto& pk = state->peaks[(size_t) (tin / spb)];
            float v = pk.load (std::memory_order_relaxed);
            if (v < 0.f || tin % spb == 0) v = 0.f;
            pk.store (juce::jmax (v, std::abs (in[0]), std::abs (in[1])), std::memory_order_relaxed);
        }

        state->putAudio (tin, 0.5f * (in[0] + in[1]));   // swell kaynağı + diske yazılacak önbellek

        float out[2] = { in[0], in[1] };
        const double tt = (double) tin / sr;
        bool sAct = false, tAct = false;

        for (const auto& e : *fx)
        {
            if (e.type == ReverseReverb)   // önceden render edilmiş swell'i çal (kendi start/len'i ile: eski swell güvenle çalınır)
            {
                for (const auto& w : *swCur)
                    if (w->id == e.id)
                    {
                        if (tin >= 0 && tin >= w->start - w->len && tin < w->start + w->len)
                        {
                            const auto idx = (size_t) (tin - (w->start - w->len));
                            for (int c = 0; c < 2; ++c) out[c] += w->sw[c][idx] * e.p[1];
                        }
                        break;
                    }
                const auto s = startSamples (e, sr), T = lenSamples (e, sr);
                if (T > 0 && tin == s + T - 1) ++refreshTick;   // bölgenin kaynağı çalındı -> worker swell'i taze sesle yenilesin
                continue;
            }
            if (tt < e.start || tt >= e.start + e.length) continue;

            if (e.type == Stutter)
            {
                sAct = true;
                const double bpm = juce::jlimit (40.0, 300.0, e.autoBpm && bpmHost > 0.0 ? bpmHost : (double) e.p[0]);
                const int want = juce::jlimit (64, (int) sbuf[0].size() - 1, (int) (sr * 60.0 / bpm * stutterBeats (e.div)));
                if (e.id != stutId || std::abs (want - stutLen) > stutLen / 200 + 1)   // BPM / nota değişince dilim baştan yakalanır
                {
                    stutId = e.id; stutPos = 0; stutLen = want;
                }
                const bool rec = stutPos < stutLen;
                const int idx = rec ? stutPos : (stutPos - stutLen) % stutLen;
                const float g = rec ? 1.f : juce::jmin (1.f, (float) juce::jmin (idx, stutLen - 1 - idx) / 48.f);
                for (int c = 0; c < 2; ++c)
                {
                    if (rec) sbuf[c][(size_t) idx] = out[c];
                    else out[c] += (sbuf[c][(size_t) idx] * g - out[c]) * e.p[1];
                }
                ++stutPos;
            }
            else if (e.type == Thick)
            {
                tAct = true;
                if (e.id != thickId) { thickId = e.id; ps[0].reset(); ps[1].reset(); }
                const float ratio = std::pow (2.f, e.p[0] / 12.f);
                for (int c = 0; c < 2; ++c) out[c] += ps[c].process (in[c], ratio, (float) (0.05 * sr)) * e.p[1];
            }
        }
        if (! sAct) stutId = -1;
        if (! tAct) thickId = -1;

        ch0[i] = out[0];
        if (ch1 != nullptr) ch1[i] = out[1];
    }
}

juce::AudioProcessorEditor* MadenciProcessor::createEditor() { return new MadenciEditor (*this); }

void MadenciProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml ("MADENCI");
    xml.setAttribute ("name", state->name);
    xml.setAttribute ("midiOut", HostSeek::get().current());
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
        x->setAttribute ("autoBpm", e.autoBpm);
    }
    copyXmlToBinary (xml, dest);
}

void MadenciProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName ("MADENCI")) return;

    state->name = xml->getStringAttribute ("name", state->name);
    if (! HostSeek::get().isOpen())
    {
        const auto m = xml->getStringAttribute ("midiOut");
        if (m.isNotEmpty()) HostSeek::get().open (m);
    }

    auto id = xml->getStringAttribute ("trackId");
    if (id.isNotEmpty())
    {
        const juce::ScopedLock l (workLock);
        loadCache (*state, id);   // waveform + kaynak ses geri gelir, swell'ler worker tarafından yeniden üretilir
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
        e.length = x->getDoubleAttribute ("length", e.length);
        e.p[0] = juce::jlimit (fi.p[0].mn, fi.p[0].mx, (float) x->getDoubleAttribute ("p0", e.p[0]));   // eski Stutter (ms) değeri BPM aralığına sıkışır
        e.p[1] = (float) x->getDoubleAttribute ("p1", e.p[1]);
        e.div = juce::jlimit (0, 2, x->getIntAttribute ("div", e.div));
        e.autoBpm = x->getBoolAttribute ("autoBpm", true);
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
