#include "PluginProcessor.h"
#include "PluginEditor.h"

MadenciProcessor::MadenciProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      state (std::make_shared<TrackState>())
{
    Registry::get().add (state);
    fx = state->getEffects();
}

MadenciProcessor::~MadenciProcessor() { state->alive = false; }

bool MadenciProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto o = l.getMainOutputChannelSet();
    return (o == juce::AudioChannelSet::stereo() || o == juce::AudioChannelSet::mono()) && o == l.getMainInputChannelSet();
}

void MadenciProcessor::prepareToPlay (double sampleRate, int)
{
    sr = sampleRate;
    latency = (int) (kLatencySec * sr);
    int size = 1;
    while (size < (int) (3.0 * sr)) size <<= 1;
    mask = size - 1;
    for (int c = 0; c < 2; ++c)
    {
        ring[c].assign ((size_t) size, 0.f);
        wet[c].assign ((size_t) size, 0.f);
        scratch[c].assign ((size_t) (2.0 * sr) + 16, 0.f);
        sbuf[c].assign ((size_t) (0.6 * sr) + 16, 0.f);
        ps[c].buf.assign (16384, 0.f);
    }
    spb = juce::jmax<juce::int64> (1, std::llround (sr * TrackState::kBucketSec));
    reverb.setSampleRate (sr);
    setLatencySamples (latency);
    resetDsp();
    hasExpected = false;
}

void MadenciProcessor::resetDsp()
{
    for (int c = 0; c < 2; ++c)
    {
        std::fill (ring[c].begin(), ring[c].end(), 0.f);
        std::fill (wet[c].begin(), wet[c].end(), 0.f);
        ps[c].reset();
    }
    stutId = thickId = -1;
}

// Reverse reverb: bölgenin ilk 'len' örneğini ters çevir -> reverb -> tekrar ters çevir.
// Sonuç bölge başlangıcından önce biter (swell), wet ring'e eklenir.
void MadenciProcessor::renderSwell (const Effect& e, juce::int64 s, juce::int64 T)
{
    const int total = (int) (T * 2);
    if (total > (int) scratch[0].size()) return;

    juce::Reverb::Parameters p;
    p.roomSize = e.p[0]; p.damping = 0.35f; p.wetLevel = 1.0f; p.dryLevel = 0.0f; p.width = 1.0f; p.freezeMode = 0.0f;
    reverb.reset();
    reverb.setParameters (p);

    for (int c = 0; c < 2; ++c)
    {
        for (juce::int64 k = 0; k < T; ++k) scratch[c][(size_t) k] = ring[c][(size_t) ((s + T - 1 - k) & mask)];
        std::fill (scratch[c].begin() + T, scratch[c].begin() + total, 0.f);
    }
    reverb.processStereo (scratch[0].data(), scratch[1].data(), total);

    const float fade = (float) (0.03 * sr);   // swell başındaki tıkırtıyı önler
    for (int m = 0; m < total; ++m)
    {
        const float g = e.p[1] * juce::jmin (1.f, (float) m / fade);
        const auto idx = (size_t) ((s - T + m) & mask);
        for (int c = 0; c < 2; ++c) wet[c][idx] += scratch[c][(size_t) (total - 1 - m)] * g;
    }
}

void MadenciProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples(), nch = buffer.getNumChannels();
    if (nch < 1) return;
    for (int c = 2; c < nch; ++c) buffer.clear (c, 0, n);

    state->tryGetEffects (fx);

    bool playing = true, havePos = false;
    juce::int64 pos = internalPos;
    if (auto* ph = getPlayHead())
        if (auto info = ph->getPosition())
        {
            playing = info->getIsPlaying();
            if (auto t = info->getTimeInSamples()) { pos = *t; havePos = true; }
        }
    if (! havePos) internalPos += n;

    state->playing = playing;
    if (! playing) { hasExpected = false; return; }   // durunca dry geçir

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

        for (int c = 0; c < 2; ++c) ring[c][(size_t) (tin & mask)] = in[c];

        // reverse reverb: bölgenin 'len' örneği geldiği an swell'i üret
        for (const auto& e : *fx)
            if (e.type == ReverseReverb)
            {
                const auto s = (juce::int64) std::llround (e.start * sr);
                const auto T = (juce::int64) std::llround (juce::jmin (e.length, 0.9) * sr);
                if (T > 0 && tin == s + T - 1) renderSwell (e, s, T);
            }

        // gecikmeli (latency kadar geride) akış
        const juce::int64 tout = tin - latency;
        const auto oi = (size_t) (tout & mask);
        float d[2], out[2];
        for (int c = 0; c < 2; ++c) { d[c] = out[c] = ring[c][oi]; }

        const double tt = (double) tout / sr;
        bool sAct = false, tAct = false;
        for (const auto& e : *fx)
        {
            if (tt < e.start || tt >= e.start + e.length) continue;

            if (e.type == Stutter)
            {
                sAct = true;
                if (e.id != stutId)
                {
                    stutId = e.id; stutPos = 0;
                    stutLen = juce::jlimit (64, (int) sbuf[0].size() - 1, (int) (e.p[0] * 0.001 * sr));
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
                for (int c = 0; c < 2; ++c) out[c] += ps[c].process (d[c], ratio, (float) (0.05 * sr)) * e.p[1];
            }
        }
        if (! sAct) stutId = -1;
        if (! tAct) thickId = -1;

        for (int c = 0; c < 2; ++c) { out[c] += wet[c][oi]; wet[c][oi] = 0.f; }

        ch0[i] = out[0];
        if (ch1 != nullptr) ch1[i] = out[1];
    }
}

juce::AudioProcessorEditor* MadenciProcessor::createEditor() { return new MadenciEditor (*this); }

void MadenciProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml ("MADENCI");
    xml.setAttribute ("name", state->name);
    auto list = state->getEffects();
    for (const auto& e : *list)
    {
        auto* x = xml.createNewChildElement ("FX");
        x->setAttribute ("type", e.type);
        x->setAttribute ("start", e.start);
        x->setAttribute ("length", e.length);
        x->setAttribute ("p0", (double) e.p[0]);
        x->setAttribute ("p1", (double) e.p[1]);
    }
    copyXmlToBinary (xml, dest);
}

void MadenciProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName ("MADENCI")) return;

    state->name = xml->getStringAttribute ("name", state->name);
    std::vector<Effect> v;
    for (auto* x : xml->getChildWithTagNameIterator ("FX"))
    {
        Effect e = makeEffect (juce::jlimit (0, (int) NumFx - 1, x->getIntAttribute ("type")), x->getDoubleAttribute ("start"));
        e.length = x->getDoubleAttribute ("length", e.length);
        e.p[0] = (float) x->getDoubleAttribute ("p0", e.p[0]);
        e.p[1] = (float) x->getDoubleAttribute ("p1", e.p[1]);
        v.push_back (e);
    }
    state->setEffects (std::move (v));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MadenciProcessor(); }
