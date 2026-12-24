#pragma once
// Kural engine 2 – pitch tracking.
//
// Same foundation as PitchDetector (YIN's cumulative-mean-normalised difference), with three changes:
//   cost       the lag search runs at ~12 kHz; only the short lags (above ~600 Hz) and the chosen lag are
//              evaluated at ~24 kHz, with SSE2 dot products
//   decision   several pitch hypotheses and "unvoiced" compete from hop to hop (bounded causal decoding);
//              the frequency range of the chosen Input Type is one cost among several, never a hard limit
//   low notes  a second, longer analysis reaches 31 Hz; it runs for the Bass Instrument type, and
//              otherwise only while the normal range finds nothing periodic
// Every frame carries the input sample its estimate is centred on, so later stages can line commands up
// with the audio they belong to. prepare() allocates; process() is real-time safe and bounded.
#include <cstdint>
#include <vector>
#include "Decimator.h"
#include "Fft.h"
#include "PitchDetector.h"

namespace kural::dsp
{
enum class InputType : std::uint8_t { automatic = 0, soprano, altoTenor, lowMale, instrument, bassInstrument, count };

struct InputProfile { float lo, hi, weight; };              // preferred range in Hz, cost of leaving it
InputProfile inputProfile (InputType) noexcept;

struct TrackFrame
{
    PitchFrame pitch;                  // as the display expects it; pitch.confidence is the weight C (0…1)
    float aperiodicity = 1.0f;         // d' at the chosen lag
    float octaveMargin = 0.0f;         // cost of the best other hypothesis minus the chosen one
    bool onset = false;                // level rose by more than 6 dB in 10 ms, or first voice after a gap
};

class PitchTracker
{
public:
    void prepare (double hostSampleRate);
    void reset();
    void setInputType (InputType t) noexcept { type = t; }

    template <typename OnFrame>
    void push (float x, OnFrame&& onFrame) noexcept
    {
        ++hostCount;
        float a, b;
        if (! decA.push<true> (x, a)) return;
        write (ringA, posA, a);
        if (decB.push<true> (a, b)) { write (ringB, posB, b); if (filled < ringLen) ++filled; }
        if (++sinceHop >= hopA)
        {
            sinceHop = 0;
            if (filled >= frameB) onFrame (analyse());
        }
    }
    float hopSeconds() const noexcept { return hopSec; }
    double analysisRate() const noexcept { return fa; }
    std::uint32_t extendedRuns() const noexcept { return extCount; }

private:
    static constexpr int ringLen = 2048;                    // both rates; mirrored for contiguous reads
    static constexpr int maxHyp = 6;
    struct Hyp { float tauA = 0.0f, q = 1.0f, cost = 0.0f; };   // lag in ~24 kHz samples; q = d'

    void write (std::vector<float>& r, int& p, float v) noexcept
    {
        r[(size_t) p] = v; r[(size_t) (p + ringLen)] = v; p = (p + 1) & (ringLen - 1);
    }
    TrackFrame analyse() noexcept;
    static double difference (const float* x, int win, int tauMax, std::vector<float>& d, std::vector<float>& q) noexcept;
    void addHyp (Hyp* list, int& n, float tauA, float q) const noexcept;
    void spectrum (const float* x, int n) noexcept;
    void harmonicSupport (float f, float& support, float& evenOnly) const noexcept;
    float refine (float tauA, float& ap, float* centre = nullptr) const noexcept;

    Decimator decA, decB;
    double fs = 48000.0, fa = 24000.0, fb = 12000.0;
    int winA = 402, tauHighA = 48, tauMinA = 16, winB = 202, tauB = 202, tauExt = 380, frameB = 405, hopA = 120;
    float hopSec = 0.005f;
    int posA = 0, posB = 0, filled = 0, sinceHop = 0;
    std::int64_t hostCount = 0;
    std::vector<float> ringA, ringB, dA, qA, dB, qB;
    static constexpr int fftLen = 1024;                      // spectrum for octave decisions only
    Fft fft;
    std::vector<Fft::cpx> bins;
    std::vector<float> power, hann;

    InputType type = InputType::automatic;
    float loHz = 65.0f, hiHz = 1500.0f, lambda = 0.0f;        // effective range, moves over ~20 ms

    // decoder state: last hop's hypotheses and their accumulated costs
    Hyp prev[maxHyp];
    int nPrev = 0;
    float prevCost[maxHyp] {}, prevU = 0.0f;
    float lastTau = 0.0f;                                     // last voiced lag (0 = none)
    int sinceVoiced = 1 << 20, voicedRun = 0, extHold = 0;
    float rms10[3] { -120.0f, -120.0f, -120.0f };
    int onsetHold = 0;
    // Auto: running centre of the singer's range (log2 Hz), from reliable frames of this phrase
    float rangeCentre = 0.0f, rangeTime = 0.0f;
    std::uint32_t extCount = 0;
};
} // namespace kural::dsp
