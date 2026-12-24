// Robustness checks for the Kural processor (run in CI on Windows).
// usage: KuralStress [quick] [part]     part 1 = rates and blocks, 2 = everything else, 0/none = both
// Every check prints one line; the program exits non-zero if any check fails.
//
// Includes a real-time safety check: the global allocator is hooked and processBlock must not
// allocate or free memory, at any sample rate, block size or channel layout.
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <algorithm>
#include <map>
#include <set>
#include <thread>

// ---------------------------------------------------------------- allocation tracking
// counted only on the thread that runs processBlock (JUCE's own timer/message threads may allocate
// at the same time; that is normal and not what this checks)
namespace
{
thread_local bool trackAllocs = false;
std::atomic<long> allocsInAudio { 0 };
}
void* operator new (std::size_t n)
{
    if (trackAllocs) allocsInAudio.fetch_add (1, std::memory_order_relaxed);
    if (void* p = std::malloc (n == 0 ? 1 : n)) return p;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t n) { return operator new (n); }
void* operator new (std::size_t n, const std::nothrow_t&) noexcept
{
    if (trackAllocs) allocsInAudio.fetch_add (1, std::memory_order_relaxed);
    return std::malloc (n == 0 ? 1 : n);
}
void* operator new[] (std::size_t n, const std::nothrow_t& t) noexcept { return operator new (n, t); }
void operator delete (void* p) noexcept
{
    if (p != nullptr && trackAllocs) allocsInAudio.fetch_add (1, std::memory_order_relaxed);
    std::free (p);
}
void operator delete[] (void* p) noexcept { operator delete (p); }
void operator delete (void* p, std::size_t) noexcept { operator delete (p); }
void operator delete[] (void* p, std::size_t) noexcept { operator delete (p); }

namespace
{
int failures = 0;
void report (bool ok, const juce::String& what)
{
    std::printf ("%s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

void setParam (KuralProcessor& p, const char* id, float v)
{
    auto* prm = p.apvts.getParameter (id);
    prm->setValueNotifyingHost (prm->convertTo0to1 (v));
}

bool setLayout (KuralProcessor& p, int in, int out)
{
    juce::AudioProcessor::BusesLayout l;
    l.inputBuses.add (in == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo());
    l.outputBuses.add (out == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo());
    return p.setBusesLayout (l);
}

struct Signal
{
    enum Kind { vocal, silence, dc, impulse, nyquist, loud, tiny } kind;
    double fs;
    juce::Random rng { 11 };
    double ph = 0;
    long long t = 0;
    float next()
    {
        const long long i = t++;
        switch (kind)
        {
            case vocal:
            {
                // a sung line: harmonic tone with vibrato, gliding between notes, with breath gaps
                const double sec = (double) i / fs;
                const double f = 196.0 * std::pow (2.0, (std::floor (std::fmod (sec, 2.0) * 2.0) * 2.0) / 12.0)
                                 * std::pow (2.0, 0.4 / 12.0 * std::sin (2.0 * juce::MathConstants<double>::pi * 5.5 * sec));
                ph += 2.0 * juce::MathConstants<double>::pi * f / fs;
                const bool breath = std::fmod (sec, 1.0) > 0.85;
                const double tone = std::sin (ph) + 0.5 * std::sin (2 * ph) + 0.25 * std::sin (3 * ph);
                return (float) (breath ? 0.02 * (rng.nextFloat() * 2.0 - 1.0) : 0.25 * tone);
            }
            case silence: return 0.0f;
            case dc:      return 0.5f;
            case impulse: return i % 24000 == 0 ? 1.0f : 0.0f;
            case nyquist: return (i & 1) ? 1.0f : -1.0f;
            case loud:    return (float) (8.0 * std::sin ((double) i * 0.05));     // +18 dBFS
            case tiny:    return (float) (1.0e-30 * std::sin ((double) i * 0.05)); // denormal range
        }
        return 0.0f;
    }
};

struct Stats { bool finite = true; float peak = 0.0f; long long n = 0; long allocs = 0; };

Stats run (KuralProcessor& p, Signal sig, double seconds, int maxBlock, bool randomBlocks, int inCh, int outCh,
           std::function<void (int)> perBlock = {}, std::vector<float>* captureL = nullptr)
{
    Stats st;
    juce::Random rb (5);
    const int chans = juce::jmax (inCh, outCh);
    juce::AudioBuffer<float> buf (chans, maxBlock * 2 + 1);
    juce::MidiBuffer midi;
    midi.ensureSize (256);
    const long long total = (long long) (seconds * sig.fs);
    int block = 0;
    for (long long done = 0; done < total; ++block)
    {
        int n = randomBlocks ? 1 + rb.nextInt (maxBlock * 2) : maxBlock;       // also larger than announced
        n = (int) juce::jmin ((long long) n, total - done);
        if (perBlock) perBlock (block);
        buf.setSize (chans, n, false, false, true);
        for (int i = 0; i < n; ++i)
        {
            const float v = sig.next();
            for (int c = 0; c < chans; ++c) buf.setSample (c, i, c < inCh ? v : 0.0f);
        }
        midi.clear();
        if (block % 7 == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        allocsInAudio.store (0);
        trackAllocs = true;
        p.processBlock (buf, midi);
        trackAllocs = false;
        st.allocs += allocsInAudio.load();
        for (int c = 0; c < outCh; ++c)
        {
            const float* d = buf.getReadPointer (c);
            for (int i = 0; i < n; ++i)
            {
                if (! std::isfinite (d[i])) st.finite = false;
                st.peak = juce::jmax (st.peak, std::abs (d[i]));
            }
        }
        if (captureL != nullptr)
            for (int i = 0; i < n; ++i) captureL->push_back (buf.getSample (0, i));
        done += n;
        st.n += n;
    }
    return st;
}
} // namespace

// tests create processors as locals; Windows threads have 1 MB of stack, so the object must stay small
// (big buffers belong on the heap, allocated in prepareToPlay) — this failed once on Windows only
static_assert (sizeof (KuralProcessor) < 256 * 1024, "KuralProcessor is too large for a stack object on Windows");

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const bool quick = argc > 1 && juce::String (argv[1]) == "quick";
    const double secs = quick ? 1.5 : 6.0;
    const int part = juce::String (argv[argc - 1]).getIntValue();

    // 1. every sample rate × block-size pattern × layout: finite output, no allocation, frames produced
    //    (engine 2 with harmonies on; engine 1, for old sessions, at one block size)
    for (int engine : { kural::engineCurrent, kural::engineLegacy })
    for (double fs : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 })
        for (int blk : { 1, 64, 512, 4096 })
            for (auto [inCh, outCh] : { std::pair { 1, 1 }, std::pair { 1, 2 }, std::pair { 2, 2 } })
            {
                if (part == 2) continue;
                if (engine == kural::engineLegacy && blk != 512) continue;
                if (blk == 1 && fs > 96000.0 && quick) continue;
                KuralProcessor p;
                setParam (p, kural::ids::harmonyOn, 1.0f);
                p.setEngineRevision (engine);
                const bool ok = setLayout (p, inCh, outCh);
                p.prepareToPlay (fs, blk);
                auto st = run (p, { Signal::vocal, fs }, blk == 1 ? 0.5 : secs, blk, blk > 1, inCh, outCh);
                std::vector<KuralProcessor::AnalysisFrame> fr (2048);
                int total = 0, voiced = 0, k;
                while ((k = p.popAnalysis (fr.data(), (int) fr.size())) > 0)
                    for (int i = 0; i < k; ++i) { ++total; voiced += fr[(size_t) i].voicing == kural::dsp::Voicing::voiced; }
                report (ok && st.finite && st.allocs == 0 && st.peak < 2.0f && total > 0 && voiced > total / 3,
                        juce::String::formatted ("engine %d, %6.1f kHz, block %4d %s, %d->%d ch: finite, %ld allocs on audio thread, %d frames (%d voiced)",
                                                 engine, fs / 1000.0, blk, blk > 1 ? "(random)" : "        ", inCh, outCh, st.allocs, total, voiced));
            }

    if (part == 1) { std::printf ("\n%s\n", failures == 0 ? "all checks passed" : "SOME CHECKS FAILED"); return failures == 0 ? 0 : 1; }

    // 2. hostile signals stay finite; denormal-range input does not explode
    {
        const char* names[] = { "silence", "dc", "impulses", "nyquist", "+18 dBFS", "denormal-range" };
        Signal::Kind kinds[] = { Signal::silence, Signal::dc, Signal::impulse, Signal::nyquist, Signal::loud, Signal::tiny };
        for (int i = 0; i < 6; ++i)
        {
            KuralProcessor p;
            p.prepareToPlay (48000.0, 256);
            auto st = run (p, { kinds[i], 48000.0 }, secs, 256, true, 2, 2);
            report (st.finite && st.allocs == 0, juce::String ("hostile input: ") + names[i]
                                                     + juce::String::formatted (": finite %s, %ld allocs, peak %.2f", st.finite ? "yes" : "NO", st.allocs, st.peak));
        }
    }

    // 3. automation every block (output gain and bypass) never produces a step > the smoothing allows
    {
        KuralProcessor p;
        p.prepareToPlay (48000.0, 128);
        juce::Random r (3);
        std::vector<float> out;
        Signal s { Signal::vocal, 48000.0 };
        auto st = run (p, s, secs, 128, false, 2, 2, [&] (int b)
        {
            setParam (p, kural::ids::output, -24.0f + 36.0f * r.nextFloat());
            if (b % 37 == 0) setParam (p, kural::ids::bypass, (b / 37) % 2 == 0 ? 1.0f : 0.0f);
        }, &out);
        // largest sample-to-sample jump vs. the input's own: smoothing keeps it bounded
        float maxJump = 0.0f;
        for (size_t i = 1; i < out.size(); ++i) maxJump = juce::jmax (maxJump, std::abs (out[i] - out[i - 1]));
        report (st.finite && st.allocs == 0 && maxJump < 0.5f,
                juce::String::formatted ("automation every block: finite, no allocation, largest step %.3f", maxJump));
    }

    // 4. bypass, and harmonies off at 0 dB, give exactly the input delayed by the reported latency
    for (int mode = 0; mode < 2; ++mode)
    {
        KuralProcessor p;
        if (mode == 0) setParam (p, kural::ids::bypass, 1.0f); else { setParam (p, kural::ids::harmonyOn, 0.0f); setParam (p, kural::ids::tuneOn, 0.0f); }
        p.prepareToPlay (48000.0, 512);          // start settled (no crossfade in progress)
        const int lat = p.getLatencySamples();
        Signal a { Signal::vocal, 48000.0 }, b { Signal::vocal, 48000.0 };
        std::vector<float> out;
        run (p, a, 1.0, 512, true, 2, 2, {}, &out);
        std::vector<float> in;
        for (size_t i = 0; i < out.size(); ++i) in.push_back (b.next());
        bool exact = lat > 0;
        for (size_t i = 0; i < out.size() && exact; ++i) exact = out[i] == (i >= (size_t) lat ? in[i - (size_t) lat] : 0.0f);
        report (exact, juce::String::formatted (mode == 0 ? "parameter bypass = input delayed by the reported latency (%d samples), bit-exact"
                                                          : "tune and harmonies off, lead 0 dB = input delayed by the latency (%d samples), bit-exact", lat));
    }
    {
        // host bypass crossfades (20 ms) from the processed signal to the delayed dry one, so it never
        // clicks; once the fade has finished the output must be the delayed input, bit for bit
        KuralProcessor p;
        setParam (p, kural::ids::output, -12.0f);
        p.prepareToPlay (48000.0, 512);
        const int lat = p.getLatencySamples();
        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        Signal a { Signal::vocal, 48000.0 };
        std::vector<float> in;
        bool exact = true;
        float firstBlockMaxJump = 0.0f, prev = 0.0f;
        for (int blk = 0; blk < 12; ++blk)
        {
            for (int i = 0; i < 512; ++i) { const float v = a.next(); in.push_back (v); buf.setSample (0, i, v); buf.setSample (1, i, v); }
            p.processBlockBypassed (buf, midi);
            for (int i = 0; i < 512; ++i)
            {
                if (blk == 0) firstBlockMaxJump = juce::jmax (firstBlockMaxJump, std::abs (buf.getSample (0, i) - prev));
                prev = buf.getSample (0, i);
                const size_t t = (size_t) (blk * 512 + i);
                if (blk >= 3) exact = exact && buf.getSample (0, i) == in[t - (size_t) lat];   // 3 blocks = 32 ms > 20 ms fade
            }
        }
        report (exact && firstBlockMaxJump < 0.25f,
                juce::String::formatted ("host bypass: crossfades without a jump (largest step %.3f), then the delayed input bit-exact", firstBlockMaxJump));
    }

    // 5. output gain does what it says (-6 dB → ×0.501), harmonies off
    {
        KuralProcessor p;
        setParam (p, kural::ids::output, -6.0f);
        setParam (p, kural::ids::harmonyOn, 0.0f);
        setParam (p, kural::ids::tuneOn, 0.0f);
        p.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buf (2, 4096);
        juce::MidiBuffer midi;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < 4096; ++i) buf.setSample (c, i, 0.5f);
        p.processBlock (buf, midi);
        const float g = buf.getSample (0, 4095) / 0.5f;
        report (std::abs (g - juce::Decibels::decibelsToGain (-6.0f)) < 1e-4f, juce::String::formatted ("output -6 dB measured as x%.4f", g));
    }

    // 6. mono input on a stereo output reaches both sides
    {
        KuralProcessor p;
        setLayout (p, 1, 2);
        p.prepareToPlay (48000.0, 256);
        juce::AudioBuffer<float> buf (2, 4096);
        juce::MidiBuffer midi;
        for (int i = 0; i < 4096; ++i) { buf.setSample (0, i, 0.3f); buf.setSample (1, i, 0.0f); }
        p.processBlock (buf, midi);
        report (std::abs (buf.getSample (1, 4095) - buf.getSample (0, 4095)) < 1e-6f && buf.getSample (1, 4095) != 0.0f,
                "mono in, stereo out: both channels carry the voice");
    }

    // 6b. the harmony is the right note: a sung C4 with only voice 1 (third above) → E4 in C major,
    //     Eb4 in C minor; dry off, so the output holds the harmony alone
    for (int scale = 0; scale < 2; ++scale)
    {
        KuralProcessor p;
        setParam (p, kural::ids::harmonyOn, 1.0f);
        setParam (p, kural::ids::tuneOn, 0.0f);
        setParam (p, kural::ids::dryLevel, -60.0f);
        setParam (p, kural::ids::scale, (float) scale);            // 0 Major, 1 Natural minor
        setParam (p, kural::ids::voiceId (1, "on").toRawUTF8(), 0.0f);
        p.prepareToPlay (48000.0, 256);
        juce::AudioBuffer<float> buf (2, 256);
        juce::MidiBuffer midi;
        std::vector<float> out;
        double ph = 0.0;
        for (int blk = 0; blk < 48000 * 2 / 256; ++blk)
        {
            for (int i = 0; i < 256; ++i)
            {
                ph += 2.0 * juce::MathConstants<double>::pi * 261.63 / 48000.0;
                const float v = (float) (0.2 * (std::sin (ph) + 0.5 * std::sin (2 * ph) + 0.3 * std::sin (3 * ph)));
                buf.setSample (0, i, v); buf.setSample (1, i, v);
            }
            p.processBlock (buf, midi);
            for (int i = 0; i < 256; ++i) out.push_back (0.5f * (buf.getSample (0, i) + buf.getSample (1, i)));
        }
        kural::dsp::PitchDetector det;
        det.prepare (48000.0);
        std::vector<float> f0s;
        det.process (out.data(), (int) out.size(), [&] (const kural::dsp::PitchFrame& f)
                     { if (f.voicing == kural::dsp::Voicing::voiced && f.centreSample > 48000) f0s.push_back (f.f0Hz); });
        std::sort (f0s.begin(), f0s.end());
        const float med = f0s.empty() ? 0.0f : f0s[f0s.size() / 2];
        const float expect = scale == 0 ? 329.63f : 311.13f;
        report (! f0s.empty() && std::abs (1200.0f * std::log2 (med / expect)) < 10.0f,
                juce::String::formatted ("sung C4, voice 1 third above in C %s: harmony at %.1f Hz (expected %.1f)", scale == 0 ? "major" : "minor", med, expect));
    }

    // 6c. pitch correction: a tone sung 40 cents sharp of C4, tune on (C major, retune 0), harmonies
    //     off → the output is C4; and with the lead pitch automated every block (random sizes), no
    //     allocation and finite output
    {
        KuralProcessor p;
        setParam (p, kural::ids::harmonyOn, 0.0f);
        setParam (p, kural::ids::tuneOn, 1.0f);
        setParam (p, kural::ids::retune, 0.0f);
        p.prepareToPlay (48000.0, 256);
        juce::AudioBuffer<float> buf (2, 256);
        juce::MidiBuffer midi;
        std::vector<float> out;
        double ph = 0.0;
        const double f0 = 261.63 * std::pow (2.0, 40.0 / 1200.0);
        for (int blk = 0; blk < 48000 * 2 / 256; ++blk)
        {
            for (int i = 0; i < 256; ++i)
            {
                ph += 2.0 * juce::MathConstants<double>::pi * f0 / 48000.0;
                const float v = (float) (0.2 * (std::sin (ph) + 0.5 * std::sin (2 * ph) + 0.3 * std::sin (3 * ph)));
                buf.setSample (0, i, v); buf.setSample (1, i, v);
            }
            p.processBlock (buf, midi);
            for (int i = 0; i < 256; ++i) out.push_back (buf.getSample (0, i));
        }
        kural::dsp::PitchDetector det;
        det.prepare (48000.0);
        std::vector<float> f0s;
        det.process (out.data(), (int) out.size(), [&] (const kural::dsp::PitchFrame& f)
                     { if (f.voicing == kural::dsp::Voicing::voiced && f.centreSample > 48000) f0s.push_back (f.f0Hz); });
        std::sort (f0s.begin(), f0s.end());
        const float med = f0s.empty() ? 0.0f : f0s[f0s.size() / 2];
        report (! f0s.empty() && std::abs (1200.0f * std::log2 (med / 261.63f)) < 5.0f,
                juce::String::formatted ("tune on: C4 sung 40 c sharp comes out at %.2f Hz (expected 261.63)", med));

        KuralProcessor q;
        setParam (q, kural::ids::tuneOn, 1.0f);
        q.prepareToPlay (48000.0, 512);
        juce::Random r (11);
        auto st = run (q, { Signal::vocal, 48000.0 }, secs, 512, true, 2, 2, [&] (int b)
        {
            setParam (q, kural::ids::leadPitch, -12.0f + 24.0f * r.nextFloat());
            if (b % 23 == 0) setParam (q, kural::ids::tuneOn, (b / 23) % 2 == 0 ? 0.0f : 1.0f);
        });
        report (st.finite && st.allocs == 0 && st.peak < 2.0f,
                juce::String::formatted ("tune toggled and lead pitch automated every block: finite, %ld allocs, peak %.2f", st.allocs, st.peak));
    }

    // 6d. everything on: tune, duet, naturalness, every effect, with delay time, reverb and drive
    //     automated every block at random sizes: finite, bounded, no allocation on the audio thread
    for (double fsx : { 44100.0, 96000.0 })
    {
        KuralProcessor p;
        for (auto [id, v] : std::initializer_list<std::pair<const char*, float>> {
                 { kural::ids::tuneOn, 1.0f }, { kural::ids::duetOn, 1.0f }, { kural::ids::naturalness, 100.0f },
                 { kural::ids::eqLowCut, 150.0f }, { kural::ids::eqPresence, 6.0f }, { kural::ids::eqAir, 6.0f },
                 { kural::ids::compAmount, 80.0f }, { kural::ids::tubeDrive, 70.0f }, { kural::ids::mutateOn, 1.0f },
                 { kural::ids::delayMix, 40.0f }, { kural::ids::delayFeedback, 90.0f }, { kural::ids::delaySync, 0.0f },
                 { kural::ids::reverbMix, 50.0f }, { kural::ids::reverbDecay, 100.0f }, { kural::ids::width, 180.0f },
                 { kural::ids::voiceId (2, "on").toRawUTF8(), 1.0f }, { kural::ids::voiceId (3, "on").toRawUTF8(), 1.0f } })
            setParam (p, id, v);
        p.prepareToPlay (fsx, 512);
        juce::Random r (17);
        auto st = run (p, { Signal::vocal, fsx }, secs, 512, true, 2, 2, [&] (int)
        {
            setParam (p, kural::ids::delayTime, 10.0f + 1990.0f * r.nextFloat());
            setParam (p, kural::ids::reverbSize, 100.0f * r.nextFloat());
            setParam (p, kural::ids::tubeDrive, 100.0f * r.nextFloat());
            setParam (p, kural::ids::eqLowCut, 20.0f + 380.0f * r.nextFloat());
        });
        report (st.finite && st.allocs == 0 && st.peak < 4.0f,
                juce::String::formatted ("%.1f kHz, every effect on and automated: finite, %ld allocs, peak %.2f", fsx / 1000.0, st.allocs, st.peak));
    }

    // 6e. presets: every factory preset loads, sets what it says, and plays (finite, no allocation);
    //     a user preset saves and loads back; A/B switching restores each side exactly
    {
        const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("kural-preset-test");
        tmp.deleteRecursively();
        kural::PresetManager::setUserFolderForTests (tmp);
        KuralProcessor p;
        p.prepareToPlay (48000.0, 256);
        auto& pm = p.presets;
        pm.refresh();
        int played = 0, bad = 0;
        long allocs = 0;
        for (int i = 0; i < pm.list().size(); ++i)
        {
            if (! pm.list()[i].factory) continue;
            pm.load (i);
            for (const auto& f : kural::PresetManager::factory())
                if (pm.list()[i].name == f.name)
                    for (auto [id, val] : f.values)
                        if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (p.apvts.getParameter (id)))
                            if (std::abs (r->convertFrom0to1 (r->getValue()) - val) > 0.51f) ++bad;
            auto st = run (p, { Signal::vocal, 48000.0 }, 0.4, 256, true, 2, 2);
            if (st.finite && st.peak < 4.0f) ++played;
            allocs += st.allocs;
        }
        const int nFactory = (int) kural::PresetManager::factory().size();
        // user preset round trip
        p.apvts.getParameter (kural::ids::retune)->setValueNotifyingHost (p.apvts.getParameter (kural::ids::retune)->convertTo0to1 (123.0f));
        const bool saved = pm.saveUser ("Test Tide");
        pm.load (0);
        int userIdx = -1;
        for (int i = 0; i < pm.list().size(); ++i) if (pm.list()[i].name == "Test Tide") userIdx = i;
        pm.load (userIdx);
        const float back = p.apvts.getParameter (kural::ids::retune)->convertFrom0to1 (p.apvts.getParameter (kural::ids::retune)->getValue());
        // A/B
        pm.selectSlot (0);
        auto* rp = p.apvts.getParameter (kural::ids::reverbMix);
        rp->setValueNotifyingHost (rp->convertTo0to1 (10.0f));
        pm.selectSlot (1);
        rp->setValueNotifyingHost (rp->convertTo0to1 (70.0f));
        pm.selectSlot (0);
        const float a = rp->convertFrom0to1 (rp->getValue());
        pm.selectSlot (1);
        const float b = rp->convertFrom0to1 (rp->getValue());
        report (played == nFactory && bad == 0 && allocs == 0 && saved && userIdx >= 0 && std::abs (back - 123.0f) < 1.0f && std::abs (a - 10.0f) < 0.6f && std::abs (b - 70.0f) < 0.6f,
                juce::String::formatted ("presets: %d/%d factory presets load as defined and play (%d mismatches, %ld allocs); user preset round trip %.0f ms (123); A/B %.0f / %.0f %% (10 / 70)",
                                         played, nFactory, bad, allocs, back, a, b));
        tmp.deleteRecursively();
    }

    // 7. state: save → restore round trip, and an older/partial state falls back to defaults
    {
        KuralProcessor a, b;
        setParam (a, kural::ids::output, -7.5f);
        setParam (a, kural::ids::bypass, 1.0f);
        juce::MemoryBlock mb;
        a.getStateInformation (mb);
        b.setStateInformation (mb.getData(), (int) mb.getSize());
        const float out = b.apvts.getRawParameterValue (kural::ids::output)->load();
        const float byp = b.apvts.getRawParameterValue (kural::ids::bypass)->load();
        report (std::abs (out + 7.5f) < 0.051f && byp > 0.5f, juce::String::formatted ("state round trip: output %.1f dB, bypass %s", out, byp > 0.5f ? "on" : "off"));

        auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        bool hasVersion = xml != nullptr && xml->getIntAttribute ("stateVersion", -1) == kural::stateVersion;
        report (hasVersion, "saved state carries its state version");

        // remove the output parameter to simulate a session saved before it existed
        if (xml != nullptr)
            for (auto* c : xml->getChildIterator())
                if (c->getStringAttribute ("id") == kural::ids::output) { xml->removeChildElement (c, true); break; }
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*xml, old);
        KuralProcessor c;
        setParam (c, kural::ids::output, 5.0f);   // a stale value that must not survive
        c.setStateInformation (old.getData(), (int) old.getSize());
        const float cOut = c.apvts.getRawParameterValue (kural::ids::output)->load();
        report (std::abs (cOut) < 0.051f, juce::String::formatted ("partial (older) state: missing parameter falls back to its default (%.1f dB)", cOut));

        KuralProcessor d;
        const char junk[] = "not a state";
        d.setStateInformation (junk, (int) sizeof junk);
        report (std::abs (d.apvts.getRawParameterValue (kural::ids::output)->load()) < 0.051f, "garbage state is ignored safely");
    }

    // 7b. compatibility with 1.0, against files written by the 1.0 build itself (Tests/fixtures)
    {
        const juce::File dir (KURAL_FIXTURES);
        auto lines = [&] (const char* f) { juce::StringArray l; dir.getChildFile (f).readLines (l); l.removeEmptyStrings(); return l; };
        auto plain = [] (KuralProcessor& p, const juce::String& id) { auto* r = p.apvts.getParameter (id); return r->convertFrom0to1 (r->getValue()); };

        // parameters: same position, id, range and mapping; only the two announced defaults differ; one appended
        {
            KuralProcessor p;
            const auto& ps = p.getParameters();
            const auto l = lines ("params_1.0.csv");
            juce::StringArray moved, defaults;
            for (int i = 0; i < l.size(); ++i)
            {
                const auto f = juce::StringArray::fromTokens (l[i], ",", "");
                auto* r = i < ps.size() ? dynamic_cast<juce::RangedAudioParameter*> (ps[i]) : nullptr;
                if (r == nullptr) { moved.add (f[1]); continue; }
                const auto& nr = r->getNormalisableRange();
                auto near = [] (float a, const juce::String& b) { return std::abs (a - b.getFloatValue()) <= 1.0e-4f * juce::jmax (1.0f, std::abs (a)); };
                if (r->getParameterID() != f[1] || r->getVersionHint() != f[2].getIntValue() || r->getName (64) != f[3]
                    || ! near (nr.start, f[4]) || ! near (nr.end, f[5]) || ! near (nr.interval, f[6]) || ! near (nr.skew, f[7])) moved.add (f[1]);
                if (! near (r->convertFrom0to1 (r->getDefaultValue()), f[8])) defaults.add (f[1]);
                if (std::abs (kural::legacyDefault (*r) - f[8].getFloatValue()) > 1.0e-3f) moved.add (f[1] + " (old default)");
            }
            auto* last = dynamic_cast<juce::RangedAudioParameter*> (ps.getLast());
            report (l.size() == 74 && moved.isEmpty() && defaults.joinIntoString (" ") == "harmonyOn tuneOn" && ps.size() == 75
                        && last->getParameterID() == kural::ids::inputType && last->getVersionHint() == 5,
                    "parameters: all 74 of 1.0 keep position, id, range and mapping; new defaults only for " + defaults.joinIntoString (", ")
                        + "; inputType appended" + (moved.isEmpty() ? juce::String() : "; CHANGED: " + moved.joinIntoString (", ")));
        }

        // a new instance is a tuner
        {
            KuralProcessor p;
            report (p.engineRevision() == kural::engineCurrent && plain (p, "tuneOn") > 0.5f && plain (p, "harmonyOn") < 0.5f && plain (p, "duetOn") < 0.5f
                        && plain (p, "inputType") == 0.0f && std::abs (plain (p, "retune") - 25.0f) < 0.5f && plain (p, "tuneVibrato") == 100.0f,
                    "a new instance: tune on, harmonies and duet off, Auto, 25 ms, vibrato kept, current engine");
        }

        // saved 1.0 states: engine 1, every value as saved, gaps from the 1.0 defaults, unknown content kept
        std::map<juce::String, float> old;
        for (const auto& l : lines ("params_1.0.csv")) { const auto f = juce::StringArray::fromTokens (l, ",", ""); old[f[1]] = f[8].getFloatValue(); }
        for (const char* name : { "state_1.0_default.xml", "state_1.0_hard_tide.xml", "state_1.0_two_part.xml", "state_0.2_partial.xml" })
        {
            auto xml = juce::XmlDocument::parse (dir.getChildFile (name));
            if (xml == nullptr) { report (false, juce::String ("fixture missing: ") + name); continue; }
            juce::MemoryBlock mb, again, third;
            juce::AudioProcessor::copyXmlToBinary (*xml, mb);
            KuralProcessor p;
            setParam (p, "inputType", 3.0f);
            p.setStateInformation (mb.getData(), (int) mb.getSize());
            auto expected = old;
            for (auto* c : xml->getChildIterator()) expected[c->getStringAttribute ("id")] = (float) c->getDoubleAttribute ("value");
            juce::StringArray wrong;
            for (const auto& [id, v] : expected)
                if (p.apvts.getParameter (id) != nullptr && std::abs (plain (p, id) - v) > 0.011f) wrong.add (id);
            // a round trip through 2.0 keeps the engine; repeating it changes nothing
            p.getStateInformation (again);
            KuralProcessor q;
            q.setStateInformation (again.getData(), (int) again.getSize());
            q.getStateInformation (third);
            auto x2 = juce::AudioProcessor::getXmlFromBinary (again.getData(), (int) again.getSize());
            const bool partial = juce::String (name).contains ("partial");
            const bool unknown = ! partial || (x2->getStringAttribute ("futureProperty") == "keep me" && x2->getChildByAttribute ("id", "futureThing") != nullptr);
            report (wrong.isEmpty() && p.engineRevision() == kural::engineLegacy && q.engineRevision() == kural::engineLegacy && plain (p, "inputType") == 0.0f && again == third && unknown,
                    juce::String (name) + ": engine 1, every value as saved" + (partial ? ", gaps from the 1.0 defaults, unknown content kept" : "") + ", re-saving is stable"
                        + (wrong.isEmpty() ? juce::String() : "; WRONG: " + wrong.joinIntoString (" ")));
        }

        // the 1.0 engine inside the processor is the 1.0 engine: same samples as HarmonyEngine run by itself
        {
            auto xml = juce::XmlDocument::parse (dir.getChildFile ("state_1.0_hard_tide.xml"));
            juce::MemoryBlock mb; juce::AudioProcessor::copyXmlToBinary (*xml, mb);
            KuralProcessor p;
            p.setStateInformation (mb.getData(), (int) mb.getSize());
            for (const char* id : { "compAmount", "eqPresence", "eqAir", "delayMix", "reverbMix" }) setParam (p, id, 0.0f);
            setParam (p, "eqLowCut", 20.0f);
            p.prepareToPlay (48000.0, 256);
            kural::dsp::HarmonyEngine e; e.prepare (48000.0);
            kural::dsp::LeadParams lp; lp.tune.on = true; lp.tune.scale = kural::dsp::Scale::make (0, kural::dsp::ScaleType::major); lp.tune.retuneMs = 0.0f; lp.tune.vibrato = 0.0f; e.setLead (lp);
            Signal a { Signal::vocal, 48000.0 }, b { Signal::vocal, 48000.0 };
            std::vector<float> out; run (p, a, 2.0, 256, false, 2, 2, {}, &out);
            std::vector<float> x (out.size()), l (out.size()), lead (out.size());
            for (auto& v : x) v = b.next();
            e.process (x.data(), l.data(), nullptr, lead.data(), (int) x.size(), [] (const kural::dsp::PitchFrame&, const kural::dsp::HarmonyEngine&) {});
            float diff = 0; for (size_t i = 0; i < x.size(); ++i) diff = juce::jmax (diff, std::abs (out[i] - lead[i]));
            report (diff < 1.0e-6f, juce::String::formatted ("a 1.0 session renders through the 1.0 engine, difference %g (the mixer's rounding)", diff));
        }

        // damaged states do not erase the project
        {
            KuralProcessor p; setParam (p, "retune", 77.0f);
            juce::XmlElement empty ("KURAL"); juce::MemoryBlock mb; juce::AudioProcessor::copyXmlToBinary (empty, mb);
            p.setStateInformation (mb.getData(), (int) mb.getSize());
            p.setStateInformation (nullptr, 0);
            report (std::abs (plain (p, "retune") - 77.0f) < 0.5f, "an empty or missing state leaves the settings alone");
        }

        // factory presets expand exactly as in 1.0, except Default (the 2.0 Init); all on the current engine
        {
            std::map<juce::String, std::map<juce::String, float>> was;
            for (const auto& l : lines ("factory_1.0.csv")) { const auto f = juce::StringArray::fromTokens (l, ",", ""); was[f[0]][f[1]] = f[2].getFloatValue(); }
            KuralProcessor p;
            int same = 0; juce::StringArray wrong;
            for (int i = 0; i < p.presets.list().size(); ++i)
            {
                const auto info = p.presets.list()[i];
                if (! info.factory) continue;
                p.presets.load (i);
                bool ok = p.engineRevision() == kural::engineCurrent;
                if (info.name == "Default") ok = ok && plain (p, "tuneOn") > 0.5f && plain (p, "harmonyOn") < 0.5f;
                else for (const auto& [id, v] : was[info.name]) if (std::abs (plain (p, id) - v) > 0.011f) { ok = false; wrong.add (info.name + ":" + id); }
                same += ok;
            }
            report (same == (int) was.size() && was.size() == 31, juce::String (same) + " of 31 factory presets hold exactly the 1.0 values (Default: the new Init)" + (wrong.isEmpty() ? juce::String() : "; WRONG: " + wrong.joinIntoString (" ")));
        }

        // user presets of 1.0, A/B with a different engine on each side, upgrade and undo
        {
            const auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("kural-legacy-preset-test");
            tmp.deleteRecursively(); tmp.createDirectory();
            juce::XmlElement root ("KuralPreset"); root.setAttribute ("formatVersion", 1); root.setAttribute ("name", "Old Friend");
            root.addChildElement (juce::XmlDocument::parse (dir.getChildFile ("state_1.0_two_part.xml")).release());
            root.writeTo (tmp.getChildFile ("Old Friend.kuralpreset"));
            kural::PresetManager::setUserFolderForTests (tmp);
            KuralProcessor p;
            auto& pm = p.presets;
            int idx = -1;
            for (int i = 0; i < pm.list().size(); ++i) if (pm.list()[i].name == "Old Friend") idx = i;
            pm.selectSlot (1);
            const bool loaded = pm.load (idx) && p.engineRevision() == kural::engineLegacy && plain (p, "harmonyOn") > 0.5f && std::abs (plain (p, "leadPitch") - 2.0f) < 0.02f;
            pm.selectSlot (0);
            const bool a = p.engineRevision() == kural::engineCurrent && plain (p, "harmonyOn") < 0.5f;
            pm.selectSlot (1);
            const bool b = p.engineRevision() == kural::engineLegacy && plain (p, "harmonyOn") > 0.5f;
            const bool saved = pm.saveUser ("Old Friend 2");
            pm.load (0);
            for (int i = 0; i < pm.list().size(); ++i) if (pm.list()[i].name == "Old Friend 2") idx = i;
            const bool resaved = pm.load (idx) && p.engineRevision() == kural::engineLegacy;
            p.upgradeEngine();
            const bool up = p.engineRevision() == kural::engineCurrent && p.canUndoUpgrade() && plain (p, "harmonyOn") > 0.5f;
            setParam (p, "retune", 5.0f);
            p.undoUpgrade();
            const bool undone = p.engineRevision() == kural::engineLegacy && ! p.canUndoUpgrade() && std::abs (plain (p, "retune")) < 0.5f;
            report (loaded && a && b && saved && resaved && up && undone, "1.0 user preset keeps engine 1 through load, A/B against a 2.0 sound, save and reload; upgrade and undo restore it");
            kural::PresetManager::setUserFolderForTests ({});
            tmp.deleteRecursively();
        }
    }

    // 7c. switching engines while playing: no gap longer than the cross-fade, no jump, no allocation
    {
        KuralProcessor p;
        setParam (p, "retune", 0.0f);
        p.prepareToPlay (48000.0, 256);
        std::vector<float> out;
        double ph = 0.0;
        juce::AudioBuffer<float> buf (2, 256); juce::MidiBuffer midi;
        long allocs = 0;
        for (int b = 0; b < 900; ++b)
        {
            if (b % 150 == 149) p.setEngineRevision ((b / 150) % 2 == 0 ? 1 : 2);
            for (int i = 0; i < 256; ++i) { ph += 2.0 * juce::MathConstants<double>::pi * 222.0 / 48000.0; const float v = (float) (0.3 * std::sin (ph)); buf.setSample (0, i, v); buf.setSample (1, i, v); }
            allocsInAudio.store (0); trackAllocs = true; p.processBlock (buf, midi); trackAllocs = false; allocs += allocsInAudio.load();
            for (int i = 0; i < 256; ++i) out.push_back (buf.getSample (0, i));
        }
        float jump = 0; double quiet = 0, worstQuiet = 0;
        for (size_t i = 9600; i < out.size(); ++i)
        {
            jump = juce::jmax (jump, std::abs (out[i] - out[i - 1]));
            quiet = std::abs (out[i]) < 0.01f ? quiet + 1 : 0; worstQuiet = juce::jmax (worstQuiet, quiet);
        }
        report (allocs == 0 && jump < 0.05f && worstQuiet < 100, juce::String::formatted ("engine switched 5 times while playing: largest step %.3f, longest quiet stretch %.1f ms, %ld allocs", jump, worstQuiet / 48.0, allocs));
    }

    // 7d. cold starts: 100 fresh instances each, alone and five at a time, sound from the first sample on
    {
        std::atomic<int> silent { 0 }, broken { 0 };
        auto start = [&] (int k)
        {
            KuralProcessor p;
            const double fs = k % 3 == 0 ? 44100.0 : k % 3 == 1 ? 48000.0 : 96000.0;
            const int lead = (k % 5) * 777;                                      // silence first, or none
            const int blk = 64 << (k % 4);
            setParam (p, "retune", k % 2 == 0 ? 0.0f : 25.0f);
            p.prepareToPlay (fs, blk);
            const int lat = p.getLatencySamples(), total = lead + lat + (int) (0.25 * fs);
            juce::AudioBuffer<float> buf (2, blk); juce::MidiBuffer midi;
            double ph = 0.3, energy = 0.0; int first = -1;
            for (int t = 0; t < total; t += blk)
            {
                for (int i = 0; i < blk; ++i)
                {
                    ph += 2.0 * juce::MathConstants<double>::pi * (150.0 + 10.0 * (k % 30)) / fs;
                    const float v = t + i < lead ? 0.0f : (float) (0.2 * std::sin (ph) + 0.1 * std::sin (2.0 * ph));
                    buf.setSample (0, i, v); buf.setSample (1, i, v);
                }
                p.processBlock (buf, midi);
                for (int i = 0; i < blk; ++i)
                {
                    const float y = buf.getSample (0, i);
                    if (! std::isfinite (y)) { ++broken; return; }
                    if (first < 0 && std::abs (y) > 0.02f) first = t + i;
                    if (t + i > lead + lat + 2000) energy += y * y;
                }
            }
            if (first < lead + lat - 2 || first > lead + lat + 200 || energy < 1.0) ++silent;
        };
        for (int k = 0; k < 100; ++k) start (k);
        const int alone = silent.load() + broken.load();
        for (int round = 0; round < 20; ++round)
        {
            std::vector<std::thread> ts;
            for (int k = 0; k < 5; ++k) ts.emplace_back (start, round * 5 + k);
            for (auto& t : ts) t.join();
        }
        report (alone == 0 && silent + broken == 0, juce::String::formatted ("100 cold starts alone and 20 x 5 at once: %d silent or late, %d non-finite", silent.load(), broken.load()));
    }

    // 7e. not-a-number and infinity in the input do not survive the block they arrive in
    {
        KuralProcessor p;
        for (const char* id : { "delayMix", "reverbMix", "tubeDrive", "compAmount" }) setParam (p, id, 40.0f);
        p.prepareToPlay (48000.0, 256);
        juce::AudioBuffer<float> buf (2, 256); juce::MidiBuffer midi;
        bool finite = true; double energy = 0; double ph = 0;
        for (int b = 0; b < 400; ++b)
        {
            for (int i = 0; i < 256; ++i) { ph += 0.03; const float v = (float) (0.2 * std::sin (ph)); buf.setSample (0, i, v); buf.setSample (1, i, v); }
            if (b % 50 == 10) { buf.setSample (0, 7, std::numeric_limits<float>::quiet_NaN()); buf.setSample (1, 9, std::numeric_limits<float>::infinity()); }
            p.processBlock (buf, midi);
            for (int i = 0; i < 256; ++i) { finite = finite && std::isfinite (buf.getSample (0, i)) && std::isfinite (buf.getSample (1, i)); if (b > 350) energy += std::abs (buf.getSample (0, i)); }
        }
        report (finite && energy > 100.0, "NaN and infinity in the input: output stays finite and keeps playing");
    }

    // 8. changing sample rate and block size on a running instance
    {
        KuralProcessor p;
        bool fine = true;
        long allocs = 0;
        for (double fs : { 44100.0, 192000.0, 48000.0, 96000.0 })
            for (int blk : { 32, 2048, 480 })
            {
                p.prepareToPlay (fs, blk);
                auto st = run (p, { Signal::vocal, fs }, 0.3, blk, true, 2, 2);
                fine = fine && st.finite;
                allocs += st.allocs;
            }
        report (fine && allocs == 0, "re-prepared at changing sample rates and block sizes: finite, no allocation");
    }

    // 8b. header: nothing overlaps, and every entry of every menu fits its box
    {
        KuralProcessor p;
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        juce::StringArray bad;
        std::vector<juce::Component*> header;
        std::function<void (juce::Component&)> visit = [&] (juce::Component& c)
        {
            for (auto* k : c.getChildren())
            {
                if (auto* b = dynamic_cast<juce::ComboBox*> (k))
                {
                    const auto f = b->getLookAndFeel().getComboBoxFont (*b);
                    if (b->getHeight() == 32)
                        for (int i = 0; i < b->getNumItems(); ++i)
                            if (juce::GlyphArrangement::getStringWidth (f, b->getItemText (i)) > (float) b->getWidth() - 30.0f) bad.add ("cut: " + b->getItemText (i));
                }
                else visit (*k);
                if (k->getHeight() == 32 && k->getY() == 8) header.push_back (k);
            }
        };
        visit (*ed);
        for (size_t i = 0; i < header.size(); ++i)
            for (size_t j = i + 1; j < header.size(); ++j)
                if (header[i]->getBounds().intersects (header[j]->getBounds())) bad.add ("overlap");
        report (header.size() == 10 && bad.isEmpty(), "header: 10 controls, no overlap, every input type, key and scale name fits " + bad.joinIntoString (", "));
    }

    // 9. the editor opens and closes repeatedly without leaks or crashes (headless)
    {
        KuralProcessor p;
        p.prepareToPlay (48000.0, 512);
        run (p, { Signal::vocal, 48000.0 }, 1.0, 512, false, 2, 2);
        bool ok = true;
        for (int i = 0; i < 5; ++i)
        {
            std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
            ok = ok && ed != nullptr && ed->getWidth() > 0;
            ed->setSize (ed->getWidth() * 3 / 2, ed->getHeight() * 3 / 2);
        }
        report (ok, "editor created, resized and destroyed 5 times");
    }

    std::printf ("\n%s\n", failures == 0 ? "all checks passed" : "SOME CHECKS FAILED");
    return failures == 0 ? 0 : 1;
}
