#pragma once
// Kural engine 2 – tuner first: a stereo lead in tune, harmonies when they are asked for.
//
//   L, R ─► VocalHistory ◄─ reference (mid, or the side that carries the voice)
//                 │              └► PitchTracker ─► NoteTuner ─► CommandTrack (stamped with input time)
//                 ├► PeriodMarker (shared marks and segments) ◄──────┘
//                 ├► lead: GrainVoice<2> + original signal between segments ─► lead L/R
//                 └► active harmonies, duet: GrainVoice<1> ─► pan ─► L/R
//
// Same outer contract as HarmonyEngine (engine 1): constant latency, harmonies added to the output
// buffers, the caller delays the dry signal. Work that is switched off is not executed.
// prepare() allocates; process() is real-time safe and bounded.
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include "HarmonyEngine.h"
#include "LinkedPsola.h"
#include "NoteTuner.h"
#include "PitchTracker.h"

namespace kural::dsp
{
// one analysis frame, everything the lead's path decided (diagnostic builds only, KURAL_TRACE = 1)
struct TraceRecord
{
    std::uint32_t sequence = 0;
    std::uint8_t voicing = 0, onset = 0, reference = 0, vibratoFit = 0;
    std::int64_t centre = 0, arrival = 0, segment = 0, mark = 0;
    float f0 = 0, aperiodicity = 0, octaveMargin = 0, rmsDb = 0, confidence = 0;
    float raw = 0, trend = 0, targetBefore = 0, target = 0, age = 0, vibrato = 0, flex = 0, desired = 0, applied = 0;
    float coverage = 0, ratio = 0, energyIn = 0, energyOut = 0, band = 0;
    std::uint32_t guards = 0;
};
static_assert (sizeof (TraceRecord) <= 128, "a trace record stays within 128 bytes");

class TuneEngine
{
public:
    static constexpr int maxVoices = HarmonyEngine::maxVoices;

    void prepare (double sampleRate);
    void reset();
    int latency() const noexcept { return history.latency(); }

    void setParams (const HarmonyEngineParams& p) noexcept { params = p; planner.setScale (p.scale); }
    void setLead (const LeadParams& p) noexcept { lead = p; tuner.setParams (p.tune); }
    void setVoice (int index, const HarmonyVoiceParams& v) noexcept;
    void setDuet (const DuetParams& d) noexcept { duet = d; }
    void setInputType (InputType t) noexcept { tracker.setInputType (t); }
    void setLab (int kernel, bool servo, bool centring) noexcept { labKernel = kernel; labServo = servo; labCentring = centring; }

    // in: left and right (the same pointer for mono). harmL/harmR: added to; harmR may be null.
    // leadL/leadR receive the processed lead (the delayed input where nothing is periodic), or nothing while
    // the lead is not active – the caller plays its own delayed dry signal then.
    template <typename OnFrame>
    void process (const float* inL, const float* inR, float* harmL, float* harmR, float* leadL, float* leadR, int n, OnFrame&& onFrame) noexcept
    {
        for (int i = 0; i < n; ++i)
        {
            const float l = inL[i], r = inR[i];
            const float ref = reference (l, r);
            history.push (l, r, ref);
            tracker.push (ref, [&] (const TrackFrame& f) { frame (f); onFrame (f.pitch, *this); });
            marker.advance (history, commands);

            const std::int64_t t = history.outputTime();
            if (t < 0) { leadL[i] = leadR[i] = 0.0f; continue; }
            const float open = 1.0f - marker.covered();
            if (lead.active()) { leadRunning = true; leadIdle = 0; }
            else if (leadRunning && ++leadIdle > history.latency() * 2) { leadRunning = false; leadVoice.reset(); }
            if (leadRunning)
            {
                float y[2];
                leadVoice.next (history, commands, marker, y);
                leadL[i] = open > 0.0f ? y[0] + open * history.at (0, t) : y[0];
                leadR[i] = open > 0.0f ? y[1] + open * history.at (1, t) : y[1];
            }
            else leadL[i] = leadR[i] = 0.0f;

            if (activeCount == 0 && ! duetRunning) continue;
            const float direct = open * history.at (2, t);
            harmGain += (params.harmonyGain - harmGain) * fadeCoef;          // the level and the main switch never step
            float a = 0.0f, b = 0.0f;
            for (int k = 0; k < activeCount; ++k)
            {
                const int v = active[(size_t) k];
                auto& st = state[(size_t) v];
                const auto& vp = voiceParams[(size_t) v];
                float y;
                voices[(size_t) v].next (history, commands, marker, &y);
                y += direct * params.unvoicedGain;
                st.fade += ((vp.on ? 1.0f : 0.0f) - st.fade) * fadeCoef;
                y = human (st, y) * st.fade * harmGain;
                st.gainL += (st.panL - st.gainL) * smoothCoef;
                st.gainR += (st.panR - st.gainR) * smoothCoef;
                a += y * st.gainL; b += y * st.gainR;
            }
            if (duetRunning)
            {
                auto& st = duetState;
                float y;
                duetVoice.next (history, commands, marker, &y);
                y += direct * 0.6f;
                st.fade += ((duet.on ? 1.0f : 0.0f) - st.fade) * fadeCoef;
                y = human (st, y) * st.fade * duet.gain;
                st.gainL += (st.panL - st.gainL) * smoothCoef;
                st.gainR += (st.panR - st.gainR) * smoothCoef;
                a += y * st.gainL; b += y * st.gainR;
            }
            harmL[i] += a;
            if (harmR != nullptr) harmR[i] += b; else harmL[i] += b;
        }
    }

    // for displays
    bool leadVoiced() const noexcept { return lastVoiced; }
    float leadMidi() const noexcept { return lastLead; }
    float leadShift() const noexcept { return tuner.correctionSemis() + lead.transposeSemis; }
    float leadCorrection() const noexcept { return tuner.correctionSemis(); }
    bool leadActive() const noexcept { return lead.active(); }
    float voiceShift (int v) const noexcept { return state[(size_t) v].shift; }
    bool voiceActive (int v) const noexcept { return voiceParams[(size_t) v].on; }

    // counters (tests): loops that hit their bound, reads refused because they would reach into the future
    std::uint32_t guardHits() const noexcept;
    std::int64_t lateReads() const noexcept;
    int runningVoices() const noexcept { return activeCount; }
    const PeriodMarker& markerForTests() const noexcept { return marker; }

   #if KURAL_TRACE
    int drainTrace (TraceRecord* dest, int max) noexcept;      // one reader, off the audio thread
    std::uint32_t droppedTraces() const noexcept { return traceDropped.load(); }
   #endif

private:
    struct VoiceState
    {
        float fade = 0.0f, shift = 0.0f, panL = 0.7071f, panR = 0.7071f, gainL = 0.0f, gainR = 0.0f;
        std::uint32_t rng = 1;
        float driftTarget = 0.0f, drift = 0.0f, timeTarget = 0.0f, timeMs = 0.0f, walkLeft = 0.0f;
        std::vector<float> delay;
        int w = 0, fresh = 0;                                 // samples written since the voice was switched on
        float delaySmp = 0.0f;
        bool listed = false;
    };
    float reference (float l, float r) noexcept;
    void chooseReference() noexcept;
    void frame (const TrackFrame&) noexcept;
    void updateVoices (float dt) noexcept;
    void refreshActive() noexcept;
    static void walk (VoiceState&, float dt, float amount, float baseMs, float rangeMs, float cents) noexcept;
    float human (VoiceState& st, float x) noexcept
    {
        const int m = (int) st.delay.size() - 1;
        st.delay[(size_t) st.w] = x;
        const float d = std::min (st.delaySmp, (float) m - 3.0f), pos = (float) st.w - d, fl = std::floor (pos), t = pos - fl;
        const int i0 = (int) fl;
        // what the line held before the voice was switched on is never heard
        const float y = d + 1.0f < (float) st.fresh ? st.delay[(size_t) (i0 & m)] * (1.0f - t) + st.delay[(size_t) ((i0 + 1) & m)] * t : (d < 1.0e-3f ? x : 0.0f);
        st.w = (st.w + 1) & m;
        if (st.fresh < m) ++st.fresh;
        st.delaySmp += (st.timeMs * 0.001f * (float) fs - st.delaySmp) * delayGlide;
        return y;
    }

    VocalHistory history;
    CommandTrack commands;
    PeriodMarker marker;
    GrainTables tables;
    PitchTracker tracker;
    NoteTuner tuner;
    HarmonyPlanner planner;
    GrainVoice<2> leadVoice;
    std::array<GrainVoice<1>, maxVoices> voices;
    GrainVoice<1> duetVoice;

    HarmonyEngineParams params;
    LeadParams lead;
    DuetParams duet;
    std::array<HarmonyVoiceParams, maxVoices> voiceParams {};
    std::array<VoiceState, maxVoices> state {};
    VoiceState duetState;
    std::array<int, maxVoices> active {};
    int activeCount = 0, leadIdle = 0, labKernel = 2;
    bool leadRunning = false, duetRunning = false, labServo = true, labCentring = true;

    // analysis reference: weights of left and right, and the energies that choose them
    float wL = 0.5f, wR = 0.5f, wantL = 0.5f, wantR = 0.5f, refCoef = 0.0f, energyCoef = 0.0f;
    float eL = 0.0f, eR = 0.0f, eM = 0.0f, eS = 0.0f;
    int refKind = 0, refPending = 0, refVotes = 0, refCount = 0;

    double fs = 48000.0;
    float harmGain = 1.0f, fadeCoef = 0.0f, smoothCoef = 0.0f, delayGlide = 0.0f, lastLead = 0.0f, silent = 0.0f;
    bool lastVoiced = false;

   #if KURAL_TRACE
    static constexpr std::uint32_t traceSize = 4096;
    std::vector<TraceRecord> traceRing = std::vector<TraceRecord> (traceSize);
    std::atomic<std::uint32_t> traceWrite { 0 }, traceRead { 0 }, traceDropped { 0 };
    std::uint32_t traceSeq = 0;
   #endif
};
} // namespace kural::dsp
