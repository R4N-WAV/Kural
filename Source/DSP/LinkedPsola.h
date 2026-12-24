#pragma once
// Kural engine 2 – linked stereo pitch-synchronous resynthesis.
//
// What is different from Psola.h (engine 1, kept for old sessions):
//   stereo      both original channels are kept and read with the same marks, spacing, window and gain, so
//               the stereo image, one-sided and opposite-polarity recordings survive tuning
//   commands    every pitch estimate and correction is stamped with the input sample it belongs to and is
//               looked up there, so the correction lines up with the sound it was measured on
//   voicing     marks exist only in periodic stretches ("segments"), found with look-ahead from the
//               engine's latency; everything else is the original signal at the same delay, untouched
//   alignment   a segment starts with its grains exactly on the input: a voice that needs no correction
//               is the input, sample for sample
//   window      a two-period Hann grain for voices. For nearly pure tones and shifts up to a semitone, a
//               quadratic B-spline over three periods: a Hann grain adds harmonics a sine does not have
//               (−37 dB at 30 cents), the spline does not. On vowels it is the other way round – the spline
//               thins out the upper partials (measured, VALIDATION.md) – so the sound decides, period by period
//
// Clock: input sample `now` arrives; the output sample is tOut = now − latency. A grain centred at ts is
// laid down when tOut reaches its left edge, and may read input up to `now` only.
// prepare() allocates; everything else is real-time safe and bounded.
#include <cstdint>
#include <vector>

namespace kural::dsp
{
// ---- input: left, right and the analysis reference; every read is contiguous (mirrored rings)
class VocalHistory
{
public:
    void prepare (double sampleRate);
    void reset();
    void push (float l, float r, float ref) noexcept
    {
        const auto i = (size_t) (++tNow & mask);
        buf[0][i] = buf[0][i + size] = l;
        buf[1][i] = buf[1][i + size] = r;
        buf[2][i] = buf[2][i + size] = ref;
        if (l != r) lastStereo = tNow;
    }
    const float* from (int ch, std::int64_t i) const noexcept { return buf[ch].data() + (size_t) (i & mask); }   // valid for size samples
    float at (int ch, std::int64_t i) const noexcept { return buf[ch][(size_t) (i & mask)]; }
    std::int64_t now() const noexcept { return tNow; }
    std::int64_t outputTime() const noexcept { return tNow - lat; }
    int latency() const noexcept { return lat; }
    double sampleRate() const noexcept { return fs; }
    std::int64_t capacity() const noexcept { return (std::int64_t) size; }
    bool monoSince (std::int64_t i) const noexcept { return lastStereo < i; }
    float maxPeriod() const noexcept { return pMax; }
    float minPeriod() const noexcept { return pMin; }

private:
    double fs = 48000.0;
    int lat = 0;
    float pMax = 1600.0f, pMin = 30.0f;
    size_t size = 0;
    std::int64_t mask = 0, tNow = -1, lastStereo = -1;
    std::vector<float> buf[3];
};

// ---- pitch and correction, stamped with input time
struct PitchCommand
{
    std::int64_t at = 0;
    float midi = 0.0f;           // tracked pitch
    float correction = 0.0f;     // semitones
    float motion = 1.0f;         // share of the period-to-period jitter that is kept (0 = flat line)
    bool voiced = false;
};
class CommandTrack
{
public:
    void reset() noexcept { count = 0; }
    void push (const PitchCommand& c) noexcept { ring[(size_t) (count++ & mask)] = c; }
    std::int64_t newest() const noexcept { return count > 0 ? ring[(size_t) ((count - 1) & mask)].at : -1; }
    // the command in force at input time t; between frames pitch is interpolated, a change of note is a step
    bool sample (double t, double reach, PitchCommand& out) const noexcept;
private:
    static constexpr std::int64_t mask = 63;
    PitchCommand ring[64];
    std::int64_t count = 0;
};

// ---- periodic stretches and the marks inside them
struct Mark
{
    double pos = 0.0;
    float period = 0.0f, tone = 0.0f;       // tone: 1 = nearly a single sine (whistle, flute, sub), 0 = a voice's rich spectrum
    std::int64_t segment = -1;
};
struct Segment
{
    std::int64_t id = -1, firstMark = 0;
    double start = 0.0, end = 0.0;          // first and last real mark
    double fadeIn = 0.0, fadeInLen = 1.0, fadeOut = 0.0, fadeOutLen = 1.0;
    bool open = false;
};
class PeriodMarker
{
public:
    void prepare (const VocalHistory&);
    void reset();
    void advance (const VocalHistory&, const CommandTrack&) noexcept;      // once per input sample
    // cross-fade weights of the two segment lanes at the output time (0 = original signal, 1 = resynthesis)
    float lane (int k) const noexcept { return cover[k]; }
    float covered() const noexcept { return coverSum; }

    std::int64_t segments() const noexcept { return segCount; }
    const Segment& segment (std::int64_t id) const noexcept { return segs[(size_t) (id & segMask)]; }
    std::int64_t marks() const noexcept { return markCount; }
    const Mark& mark (std::int64_t i) const noexcept { return ring[(size_t) (i & markMask)]; }
    std::uint32_t guardHits() const noexcept { return guards; }

private:
    bool step (const VocalHistory&, const CommandTrack&) noexcept;
    float align (const VocalHistory&, double from, float period, float range, double& lag, float* tone = nullptr) const noexcept;
    void add (double pos, float period, float tone) noexcept;
    void open (double pos, float period, float tone, std::int64_t tOut) noexcept;
    void close (std::int64_t tOut) noexcept;

    static constexpr std::int64_t segMask = 15, markMask = 4095;
    Segment segs[16];
    std::vector<Mark> ring;
    std::int64_t segCount = 0, markCount = 0, wake = 0;
    double scan = 0.0, lastPos = 0.0, fs = 48000.0;
    float lastPeriod = 0.0f, lastTone = 0.0f, cover[2] {}, coverSum = 0.0f;
    int coarse = 2, blind = 0;
    bool run = false, coverBusy = false;
    std::uint32_t guards = 0;
};

// ---- fractional reads: windowed-sinc taps, band-limited when formants move up
class GrainTables
{
public:
    static constexpr int taps = 12, phases = 256, bands = 5;
    void prepare();
    void neutral (float frac, float* c) const noexcept;                    // taps for a constant fraction
    const float* at (int band, float frac) const noexcept { return table.data() + ((size_t) band * (phases + 1) + (size_t) (frac * phases + 0.5f)) * taps; }
    static int bandFor (float step) noexcept;
private:
    std::vector<float> table;
};

struct GrainSettings
{
    float shift = 0.0f;              // semitones on top of the correction (glided)
    float formant = 0.0f;            // semitones, 0 = kept
    float glideMs = 4.0f;
    // laboratory switches (tools/qa); the defaults are what ships
    int kernel = 2;                  // 0 Hann, 1 triangle, 2 Hann, B-spline on pure tones
    bool servo = true, centring = true;
};

// one resynthesised voice; Ch = 2 reads left and right, 1 reads the reference
template <int Ch>
class GrainVoice
{
public:
    void prepare (const VocalHistory&, const GrainTables&);
    void reset();
    void set (const GrainSettings& s) noexcept { settings = s; }
    // resynthesis for the current output sample, already weighted by the segment cross-fades
    void next (const VocalHistory& h, const CommandTrack& t, const PeriodMarker& m, float* out) noexcept
    {
        const std::int64_t tOut = h.outputTime();
        if (tOut >= wake) schedule (h, t, m, tOut);
        float* a = acc.data() + (size_t) (tOut & mask) * 4;
        if (dirtyUntil < tOut) { out[0] = 0.0f; if constexpr (Ch == 2) out[1] = 0.0f; return; }
        const float w0 = m.lane (0), w1 = m.lane (1);
        float l = w0 * a[0] + w1 * a[2], r = w0 * a[1] + w1 * a[3];
        a[0] = a[1] = a[2] = a[3] = 0.0f;
        if (servoMix > 0.0f) level (h, tOut, m.covered(), l, r);
        out[0] = l;
        if constexpr (Ch == 2) out[1] = r;
    }
    float ratio() const noexcept { return lastRatio; }
    std::uint32_t guardHits() const noexcept { return guards; }
    std::int64_t lateReads() const noexcept { return late; }

private:
    void schedule (const VocalHistory&, const CommandTrack&, const PeriodMarker&, std::int64_t tOut) noexcept;
    void lay (const VocalHistory&, int laneIndex, double source, double ts, float period, float formant, float spline, float gain, std::int64_t tOut) noexcept;
    void level (const VocalHistory&, std::int64_t tOut, float cov, float& l, float& r) noexcept;
    float chooseCentre (const VocalHistory&, const Mark&, float ratio, float formant) const noexcept;

    const GrainTables* tables = nullptr;
    GrainSettings settings;
    double fs = 48000.0;
    std::vector<float> acc;                       // 4 lanes per sample: L/R of even segments, L/R of odd ones
    std::vector<float> read[2], win;
    std::int64_t mask = 0, wake = 0, dirtyUntil = -1, segment = -1, markIndex = 0;
    double ts = 0.0, lastTs = 0.0;
    bool active = false;
    float glided = 0.0f, spline = 0.0f, centre = 0.0f, centreRatio = 0.0f, lastRatio = 1.0f, lastCorrection = 0.0f;
    float inPow = 0.0f, outPow = 0.0f, gain = 1.0f, servoMix = 0.0f, powCoef = 0.0f, gainCoef = 0.0f;
    std::uint32_t guards = 0;
    std::int64_t late = 0;
};
extern template class GrainVoice<1>;
extern template class GrainVoice<2>;
} // namespace kural::dsp
