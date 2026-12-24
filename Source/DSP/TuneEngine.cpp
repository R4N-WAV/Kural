#include "TuneEngine.h"
#include "Simd.h"
#include <algorithm>

namespace kural::dsp
{
void TuneEngine::prepare (double sampleRate)
{
    fs = sampleRate > 1000.0 ? sampleRate : 48000.0;
    history.prepare (fs);
    tables.prepare();
    marker.prepare (history);
    tracker.prepare (fs);
    leadVoice.prepare (history, tables);
    for (auto& v : voices) v.prepare (history, tables);
    duetVoice.prepare (history, tables);
    int line = 1;
    while (line < (int) (0.045 * fs) + 8) line <<= 1;                 // the duet reaches 37 ms
    for (auto& st : state) st.delay.assign ((size_t) line, 0.0f);
    duetState.delay.assign ((size_t) line, 0.0f);
    delayGlide = 1.0f - (float) std::exp (-1.0 / (0.25 * fs));
    fadeCoef = 1.0f - (float) std::exp (-1.0 / (0.010 * fs));
    smoothCoef = 1.0f - (float) std::exp (-1.0 / (0.020 * fs));
    energyCoef = 1.0f - (float) std::exp (-1.0 / (0.010 * fs));
    refCoef = 1.0f - (float) std::exp (-1.0 / (0.004 * fs));
    reset();
}

void TuneEngine::reset()
{
    history.reset(); commands.reset(); marker.reset(); tracker.reset(); tuner.reset(); planner.reset();
    leadVoice.reset();
    for (auto& v : voices) v.reset();
    duetVoice.reset();
    auto fresh = [] (VoiceState& st, std::uint32_t seed)
    {
        auto line = std::move (st.delay);
        st = VoiceState {};
        st.delay = std::move (line);
        std::fill (st.delay.begin(), st.delay.end(), 0.0f);
        st.rng = seed;
    };
    for (int v = 0; v < maxVoices; ++v) fresh (state[(size_t) v], 0x9E3779B9u * (std::uint32_t) (v + 1));     // fixed seeds: renders repeat
    fresh (duetState, 0xA5A5F00Du);
    harmGain = params.harmonyGain;
    activeCount = 0; leadIdle = 0; leadRunning = duetRunning = false;
    wL = wR = wantL = wantR = 0.5f;
    eL = eR = eM = eS = 0.0f;
    refKind = refPending = refVotes = refCount = 0;
    lastLead = silent = 0.0f; lastVoiced = false;
    refreshActive();
    updateVoices (tracker.hopSeconds());
   #if KURAL_TRACE
    traceWrite = traceRead = traceDropped = 0; traceSeq = 0;
   #endif
}

// ------------------------------------------------------------------------------ analysis reference
// The mid signal is analysed unless it has lost the voice (one-sided or opposite-polarity recordings).
// Left and right are only ever combined for the analysis; what is heard is read from each channel.
float TuneEngine::reference (float l, float r) noexcept
{
    const float m = 0.5f * (l + r), s = 0.5f * (l - r);
    eL += (l * l - eL) * energyCoef; eR += (r * r - eR) * energyCoef;
    eM += (m * m - eM) * energyCoef; eS += (s * s - eS) * energyCoef;
    if (++refCount >= 32) { refCount = 0; chooseReference(); }
    if (wL == 0.5f && wR == 0.5f) return m;
    wL += (wantL - wL) * refCoef; wR += (wantR - wR) * refCoef;
    if (std::abs (wL - wantL) + std::abs (wR - wantR) < 1.0e-6f) { wL = wantL; wR = wantR; }
    return wL * l + wR * r;
}

void TuneEngine::chooseReference() noexcept
{
    const float strongest = std::max (eL, eR);
    if (strongest < 1.0e-9f) { refVotes = 0; return; }
    const float e[4] = { eM, eL, eR, eS };                             // 0 mid, 1 left, 2 right, 3 side
    int want = refKind;
    const float top = std::max ({ e[0], e[1], e[2], e[3] });
    auto score = [&] (int k) { return std::sqrt (e[k] / top); };
    if (eM > 0.25f * strongest) want = refKind == 0 || score (0) > score (refKind) - 0.12f ? 0 : refKind;
    else
    {
        want = eL >= eR ? 1 : 2;
        if (refKind != 0 && refKind != want && score (want) < score (refKind) + 0.12f) want = refKind;
    }
    if (want == refKind) { refVotes = 0; return; }
    const bool lost = e[refKind] < 0.01f * strongest;                  // nothing left to analyse: at once
    refVotes = want == refPending ? refVotes + 1 : 1;
    refPending = want;
    if (! lost && refVotes < (int) (0.015 * fs / 32.0)) return;
    // keep the polarity the marks were set on, so the period grid carries over
    float sign = 1.0f;
    if (! lost && history.now() > 512)
    {
        const std::int64_t from = history.now() - 480;
        float x = 0.0f;
        const float *a = history.from (2, from), *l = history.from (0, from), *r = history.from (1, from);
        const float nl = want == 0 ? 0.5f : want == 1 ? 1.0f : 0.0f, nr = want == 0 ? 0.5f : want == 2 ? 1.0f : 0.0f;
        x = nl * simd::dot (a, l, 480) + nr * simd::dot (a, r, 480);
        if (x < 0.0f) sign = -1.0f;
    }
    wantL = sign * (want == 0 ? 0.5f : want == 1 ? 1.0f : 0.0f);
    wantR = sign * (want == 0 ? 0.5f : want == 2 ? 1.0f : 0.0f);
    refKind = want; refVotes = 0;
    if (lost) { wL = wantL; wR = wantR; }
    else if (wL == 0.5f && wR == 0.5f) wL = 0.49999f;                  // leave the fast path
}

// ------------------------------------------------------------------------------- one analysis frame
void TuneEngine::setVoice (int index, const HarmonyVoiceParams& v) noexcept
{
    if (index < 0 || index >= maxVoices) return;
    auto& old = voiceParams[(size_t) index];
    const bool switched = old.on != v.on;
    old = v;
    auto& st = state[(size_t) index];
    const float p = std::clamp (v.pan, -1.0f, 1.0f);
    if (v.on || st.listed)
    {
        st.panL = std::cos ((p + 1.0f) * 0.25f * 3.14159265f) * v.gain;
        st.panR = std::sin ((p + 1.0f) * 0.25f * 3.14159265f) * v.gain;
    }
    if (switched) refreshActive();
}

void TuneEngine::refreshActive() noexcept
{
    activeCount = 0;
    for (int v = 0; v < maxVoices; ++v)
    {
        auto& st = state[(size_t) v];
        const bool on = voiceParams[(size_t) v].on;
        if (on && ! st.listed)                                         // switched on: starts clean, from the current note
        {
            st.listed = true; st.fade = 0.0f; st.fresh = 0;
            st.gainL = st.panL; st.gainR = st.panR;
            st.delaySmp = st.timeMs * 0.001f * (float) fs;
            voices[(size_t) v].reset();
        }
        else if (! on && st.listed && st.fade < 1.0e-4f) { st.listed = false; st.fade = 0.0f; }
        if (st.listed) active[(size_t) activeCount++] = v;
    }
}

void TuneEngine::walk (VoiceState& st, float dt, float amount, float baseMs, float rangeMs, float cents) noexcept
{
    st.walkLeft -= dt;
    if (st.walkLeft <= 0.0f)
    {
        auto rnd = [&st]
        {
            st.rng ^= st.rng << 13; st.rng ^= st.rng >> 17; st.rng ^= st.rng << 5;
            return (float) (st.rng & 0xFFFFFF) / (float) 0xFFFFFF;
        };
        st.driftTarget = 2.0f * rnd() - 1.0f;
        st.timeTarget = rnd();
        st.walkLeft = 0.4f + 0.8f * rnd();
    }
    const float k = 1.0f - std::exp (-dt / 0.5f);
    st.drift += (st.driftTarget * cents * amount - st.drift) * k;
    st.timeMs += ((baseMs + rangeMs * st.timeTarget) * amount - st.timeMs) * k;
}

void TuneEngine::updateVoices (float dt) noexcept
{
    // the lead: the correction comes from the stamped commands, only the transpose is set here
    leadVoice.set ({ lead.transposeSemis, lead.formantSemis, 0.0f, labKernel, labServo, labCentring });

    if (activeCount > 0) refreshActive();
    const float natural = std::clamp (params.naturalness, 0.0f, 1.0f);
    for (int k = 0; k < activeCount; ++k)
    {
        const int v = active[(size_t) k];
        auto& st = state[(size_t) v];
        const auto& vp = voiceParams[(size_t) v];
        if (planner.hasNote())
        {
            const auto t = planner.target (lastLead, vp.interval);
            st.shift = t.noteMidi - (float) planner.getScale().noteOfDegree (planner.currentDegree());
        }
        else if (vp.interval.mode == IntervalMode::semitones)
            st.shift = (float) (vp.interval.steps + 12 * vp.interval.octave) + vp.interval.cents * 0.01f;
        walk (st, dt, natural, 5.0f, 20.0f, 9.0f);
        voices[(size_t) v].set ({ st.shift + 0.01f * st.drift, vp.formantSemis, params.glideMs, labKernel, labServo, labCentring });
    }

    if (duet.on && ! duetRunning)
    {
        duetRunning = true;
        duetState.fade = 0.0f; duetState.fresh = 0;
        duetVoice.reset();
    }
    else if (! duet.on && duetRunning && duetState.fade < 1.0e-4f) { duetRunning = false; duetState.fade = 0.0f; }
    if (duetRunning)
    {
        const float sp = std::clamp (duet.spread, 0.0f, 1.0f);
        walk (duetState, dt, 0.3f + 0.7f * sp, 12.0f, 25.0f, 12.0f);
        const float dp = 0.25f + 0.6f * sp;
        duetState.panL = std::cos ((dp + 1.0f) * 0.25f * 3.14159265f);
        duetState.panR = std::sin ((dp + 1.0f) * 0.25f * 3.14159265f);
        duetVoice.set ({ lead.transposeSemis + 0.01f * duetState.drift + 0.06f * sp, lead.formantSemis + 0.3f * sp, 20.0f, labKernel, labServo, labCentring });
    }
}

void TuneEngine::frame (const TrackFrame& f) noexcept
{
    const float dt = tracker.hopSeconds();
    lastVoiced = f.pitch.voicing == Voicing::voiced && f.pitch.f0Hz > 0.0f;
    PitchCommand c;
    c.at = f.pitch.centreSample;
    if (lastVoiced)
    {
        lastLead = hzToMidi (f.pitch.f0Hz);
        c.correction = tuner.update ({ lastLead, f.pitch.confidence, f.onset, dt });
        // harmonies count from the note the lead is tuned to; without tuning they decide for themselves
        if (activeCount > 0 || planner.hasNote())
        {
            if (lead.tune.on && tuner.hasNote()) planner.follow (tuner.noteDegree());
            else planner.update (lastLead, dt);
        }
        c.midi = lastLead;
        c.voiced = true;
        // hard tuning flattens the last bit of jitter between periods too; natural tuning keeps the singer's
        const float slow = 1.0f - std::exp (-lead.tune.retuneMs / 15.0f);
        c.motion = lead.tune.on ? std::max (std::clamp (lead.tune.vibrato, 0.0f, 1.0f), slow) : 1.0f;
        silent = 0.0f;
    }
    else
    {
        silent += dt;
        if (silent > 0.3f) { planner.reset(); tuner.phraseBreak(); }
    }
    commands.push (c);
    updateVoices (dt);

   #if KURAL_TRACE
    TraceRecord t;
    const auto& n = tuner.trace();
    t.sequence = traceSeq++; t.voicing = (std::uint8_t) f.pitch.voicing; t.onset = f.onset; t.reference = (std::uint8_t) refKind; t.vibratoFit = n.vibratoFit;
    t.centre = f.pitch.centreSample; t.arrival = history.now(); t.segment = marker.segments() - 1; t.mark = marker.marks() - 1;
    t.f0 = f.pitch.f0Hz; t.aperiodicity = f.aperiodicity; t.octaveMargin = f.octaveMargin; t.rmsDb = f.pitch.rmsDb; t.confidence = f.pitch.confidence;
    t.raw = n.raw; t.trend = n.trend; t.targetBefore = n.before; t.target = n.target; t.age = n.age; t.vibrato = n.vibrato; t.flex = n.capture;
    t.desired = n.desired; t.applied = n.applied; t.band = n.band; t.coverage = marker.covered(); t.ratio = leadVoice.ratio();
    t.energyIn = eM; t.energyOut = std::max (eL, eR); t.guards = guardHits();
    const auto w = traceWrite.load (std::memory_order_relaxed);
    if (w - traceRead.load (std::memory_order_acquire) >= traceSize) traceDropped.fetch_add (1, std::memory_order_relaxed);
    else { traceRing[w % traceSize] = t; traceWrite.store (w + 1, std::memory_order_release); }
   #endif
}

#if KURAL_TRACE
int TuneEngine::drainTrace (TraceRecord* dest, int max) noexcept
{
    auto r = traceRead.load (std::memory_order_relaxed);
    const auto w = traceWrite.load (std::memory_order_acquire);
    int n = 0;
    while (r != w && n < max) dest[n++] = traceRing[r++ % traceSize];
    traceRead.store (r, std::memory_order_release);
    return n;
}
#endif

std::uint32_t TuneEngine::guardHits() const noexcept
{
    std::uint32_t n = marker.guardHits() + leadVoice.guardHits() + duetVoice.guardHits();
    for (const auto& v : voices) n += v.guardHits();
    return n;
}
std::int64_t TuneEngine::lateReads() const noexcept
{
    std::int64_t n = leadVoice.lateReads() + duetVoice.lateReads();
    for (const auto& v : voices) n += v.lateReads();
    return n;
}
} // namespace kural::dsp
