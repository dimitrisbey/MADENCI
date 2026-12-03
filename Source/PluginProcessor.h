#pragma once
#include "Shared.h"

struct PitchShifter
{
    std::vector<float> buf;
    int w = 0;
    float phase = 0.f;

    void reset() { std::fill (buf.begin(), buf.end(), 0.f); w = 0; phase = 0.f; }

    // iki tap'li, çapraz geçişli delay-line pitch shifter
    float process (float x, float ratio, float win)
    {
        const int m = (int) buf.size() - 1;
        buf[(size_t) w] = x;
        phase += (1.f - ratio) / win;
        phase -= std::floor (phase);
        float out = 0.f;
        for (int k = 0; k < 2; ++k)
        {
            float ph = phase + 0.5f * (float) k;
            if (ph >= 1.f) ph -= 1.f;
            const float rp = (float) w - ph * win;
            const int i0 = (int) std::floor (rp);
            const float fr = rp - (float) i0;
            const float a = buf[(size_t) (i0 & m)], b = buf[(size_t) ((i0 + 1) & m)];
            out += (a + (b - a) * fr) * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * ph));
        }
        w = (w + 1) & m;
        return out;
    }
};

class MadenciProcessor : public juce::AudioProcessor
{
public:
    MadenciProcessor();
    ~MadenciProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "MADENCI"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    std::shared_ptr<TrackState> state;

private:
    // Reverse reverb swell'i arka plan thread'inde, track'in önbelleğindeki (diske de yazılan) kaynak sesten üretilir.
    // Parametre değişince / proje yeniden açılınca tekrar dinletmek gerekmez: kaynak bir kez duyulduysa swell ~100 ms içinde hazır olur.
    struct Swell { int id = -1; juce::int64 start = 0, len = 0; float room = 0.f; std::vector<float> sw[2]; };
    using SwellSet = std::vector<std::shared_ptr<const Swell>>;

    struct Worker : juce::Thread
    {
        explicit Worker (MadenciProcessor& o) : juce::Thread ("MADENCI worker"), owner (o) {}
        void run() override { owner.work (*this); }
        MadenciProcessor& owner;
    };

    double sr = 44100.0, bpmHost = 0.0;
    juce::int64 spb = 882, expectedPos = 0, internalPos = 0;
    bool hasExpected = false;

    std::vector<float> sbuf[2];
    std::shared_ptr<const std::vector<Effect>> fx;
    PitchShifter ps[2];
    int stutId = -1, stutPos = 0, stutLen = 1, thickId = -1;

    juce::SpinLock swLock;
    std::shared_ptr<const SwellSet> swPub = std::make_shared<SwellSet>(), swCur = swPub;
    std::vector<std::shared_ptr<const SwellSet>> retired;   // eski set'in son referansı audio thread'de düşmesin
    juce::CriticalSection workLock;                         // sr / spb / önbellek: worker ile prepareToPlay / setState arasında
    std::atomic<int> refreshTick { 0 };
    std::atomic<juce::uint32> lastPlayMs { 0 };
    int lastTick = 0;
    Worker worker { *this };

    void resetDsp();
    void work (juce::Thread&);
    void refreshSwells();
    std::shared_ptr<const Swell> renderSwell (const Effect&, juce::int64 start, juce::int64 len);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MadenciProcessor)
};
