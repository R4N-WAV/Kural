#pragma once
// Kural engine 2 – from a tracked pitch to a correction, in three separate steps:
//
//   note        which scale note is sung. Decided on a 15 ms trend with a dead band of 1 cent either side of
//               the midpoint (3 when the pitch is uncertain; up to 10 on a steady note when the singer's
//               motion is kept). A leap is taken at once, however many scale notes it passes.
//   expression  what the singer does around the note: vibrato is fitted as a sine (3 … 8.5 Hz) over the last 440 ms, and
//               taken out of the note decision, so a wide vibrato does not flip the note and a slow glide
//               is not mistaken for one. Vibrato Kept puts that share of the motion back.
//   motion      how fast the correction follows: Retune Speed (one pole), stretched on held notes by Humanize.
//
// Works in cents; positive correction = up. One call per analysis frame (5 ms). No allocation.
#include <cstdint>
#include "Harmony.h"
#include "PitchCorrector.h"

namespace kural::dsp
{
class NoteTuner
{
public:
    struct Input
    {
        float midi = 0.0f;               // tracked pitch
        float confidence = 1.0f;         // 0 … 1
        bool onset = false;              // a new sound started
        float dt = 0.005f;               // seconds since the previous frame
    };
    struct Trace                         // everything the decision used (diagnostics and display)
    {
        float raw = 0, trend = 0, target = 0, before = 0, vibrato = 0, capture = 1, desired = 0, applied = 0, age = 0, band = 0;
        bool vibratoFit = false, changed = false;
    };

    void setParams (const CorrectionParams& p) noexcept
    {
        if (p.scale.root != params.scale.root || p.scale.mask != params.scale.mask) haveNote = false;
        params = p;
        if (p.scale.size() <= 0) params.scale = Scale::make (0, ScaleType::chromatic);     // never without a legal note
    }
    const CorrectionParams& getParams() const noexcept { return params; }
    void reset() noexcept;
    void phraseBreak() noexcept { haveNote = false; count = 0; correction = 0.0f; fitStrength = 0.0f; fitOk = 0; pendingJump = 0; havePending = false; }

    float update (const Input&) noexcept;                 // returns the correction in semitones
    float correctionSemis() const noexcept { return params.on ? 0.01f * correction : 0.0f; }
    bool hasNote() const noexcept { return haveNote; }
    int noteDegree() const noexcept { return degree; }
    const Trace& trace() const noexcept { return tr; }

private:
    void fitVibrato() noexcept;

    CorrectionParams params;
    Trace tr;
    static constexpr int histLen = 88;                    // 440 ms: 1.3 cycles at the slowest vibrato fitted
    float hist[histLen] {}, weight[histLen] {};           // cents, squared confidence; newest at pos − 1
    int pos = 0, count = 0;
    float at (int back) const noexcept { return hist[(pos - 1 - back + 2 * histLen) % histLen]; }

    int degree = 0, pending = 0, pendingJump = 0;
    bool haveNote = false, havePending = false;
    float note = 0.0f, trend = 0.0f, correction = 0.0f, age = 0.0f, noteCentre = 0.0f, centreAge = 0.0f;
    // vibrato fit: x(t) = b0 + b1 t + A sin + B cos, t = 0 at the newest frame
    float fitB0 = 0, fitB1 = 0, fitA = 0, fitB = 0, fitF = 0, fitAge = 0, fitStrength = 0;
    int fitOk = 0, sinceFit = 0;
    float vib[3] {};
};
} // namespace kural::dsp
