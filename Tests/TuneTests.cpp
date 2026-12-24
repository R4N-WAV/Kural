// Engine 2: the note controller on known pitch tracks, the tracker's input types and low range, and the
// stereo engine on audio. Expected values come from the definitions, not from the code under test.
#include "TestSupport.h"
#include "DSP/TuneEngine.h"

using namespace kural::test;
using namespace kural::dsp;

namespace
{
constexpr float hop = 0.005f;
const Scale fsMinor = Scale::make (6, ScaleType::naturalMinor);
const Scale chromatic = Scale::make (0, ScaleType::chromatic);

CorrectionParams tuning (const Scale& s, float retuneMs, float kept)
{
    CorrectionParams p; p.on = true; p.scale = s; p.retuneMs = retuneMs; p.vibrato = kept;
    return p;
}

struct Stereo { std::vector<float> l, r; int latency = 0; std::uint32_t guards = 0; std::int64_t late = 0; };

// the engine's lead for a stereo input; `cut` gives the size of the next block
Stereo render (const std::vector<float>& l, const std::vector<float>& r, double fs, const LeadParams& lp, InputType type = InputType::automatic,
               std::function<int()> cut = [] { return 256; }, TuneEngine* reuse = nullptr)
{
    TuneEngine own;
    TuneEngine& e = reuse != nullptr ? *reuse : own;
    e.setInputType (type);
    if (reuse == nullptr) e.prepare (fs); else e.reset();
    Stereo o;
    o.latency = e.latency();
    o.l.assign (l.size(), 0.0f); o.r.assign (l.size(), 0.0f);
    std::vector<float> h (l.size(), 0.0f);
    for (size_t i = 0; i < l.size();)
    {
        const int n = (int) std::min<size_t> ((size_t) std::max (0, cut()), l.size() - i);
        e.setLead (lp);
        e.process (&l[i], &r[i], &h[i], &h[i], &o.l[i], &o.r[i], n, [] (const PitchFrame&, const TuneEngine&) {});
        i += (size_t) n;
    }
    o.guards = e.guardHits(); o.late = e.lateReads();
    return o;
}
std::vector<float> aligned (const std::vector<float>& y, int latency) { return { y.begin() + latency, y.end() }; }

LeadParams hard (const Scale& s = chromatic) { LeadParams p; p.tune = tuning (s, 0.0f, 0.0f); return p; }

double rmsDb (const std::vector<float>& v, size_t a, size_t b)
{
    double e = 1e-30;
    for (size_t i = a; i < b && i < v.size(); ++i) e += (double) v[i] * v[i];
    return 10.0 * std::log10 (e / (double) (b - a));
}

// energy further than 15 Hz from the strongest line, against all of it (Hann, 360 ms), by projection on a grid
double impurityDb (const std::vector<float>& v, double fs, size_t from, double near)
{
    const int n = (int) (0.36 * fs);
    double total = 0.0;
    std::vector<double> x ((size_t) n);
    for (int i = 0; i < n; ++i) { const double w = 0.5 - 0.5 * std::cos (2.0 * pi * (i + 0.5) / n); x[(size_t) i] = w * v[from + (size_t) i]; total += x[(size_t) i] * x[(size_t) i]; }
    auto power = [&] (double f) { double c = 0, s = 0; for (int i = 0; i < n; ++i) { c += x[(size_t) i] * std::cos (2 * pi * f * i / fs); s += x[(size_t) i] * std::sin (2 * pi * f * i / fs); } return c * c + s * s; };
    // Parseval over bins of width fs/n; the carrier's bins are those within ±15 Hz
    double carrier = 0.0;
    const double bin = fs / n;
    for (double f = std::ceil ((near - 15.0) / bin) * bin; f <= near + 15.0; f += bin) carrier += power (f);
    return 10.0 * std::log10 (std::max (1e-12, 1.0 - 2.0 * carrier / (n * total)));
}

double medianMidi (const std::vector<float>& y, double fs, double t0, double t1)
{
    std::vector<double> m;
    for (const auto& f : analyse (y, fs)) { const double t = (double) f.centreSample / fs; if (t > t0 && t < t1 && f.voicing == Voicing::voiced) m.push_back (hzToMidi (f.f0Hz)); }
    if (m.empty()) return 0.0;
    std::sort (m.begin(), m.end());
    return m[m.size() / 2];
}
} // namespace

void tuneTests()
{
    // ------------------------------------------------------------------------------ controller
    {   // command arithmetic: 30 cents sharp → −30 cents
        NoteTuner t; t.setParams (tuning (chromatic, 0.0f, 0.0f));
        const float c = 100.0f * t.update ({ 57.30f, 1.0f, true, hop });
        report (std::abs (c + 30.0f) < 0.01f, fmt ("hard: 30 c sharp gives a command of %.3f c (expected -30)", c));
    }
    {   // one pole, 25 ms: −5.4381 c after one frame, −18.9636 after five
        NoteTuner t; t.setParams (tuning (chromatic, 25.0f, 0.0f));
        float a = 0, b = 0;
        for (int i = 0; i < 5; ++i) { b = 100.0f * t.update ({ 57.30f, 1.0f, i == 0, hop }); if (i == 0) a = b; }
        report (std::abs (a + 5.4381f) < 0.002f && std::abs (b + 18.9636f) < 0.004f, fmt ("retune 25 ms: %.4f c after one frame, %.4f after five (expected -5.4381, -18.9636)", a, b));
    }
    {   // F# minor, A3 (57) → B3 (59): the edge is 58 ± 1 cent, both ways
        auto settle = [] (float from, float to)
        {
            NoteTuner t; t.setParams (tuning (fsMinor, 0.0f, 0.0f));
            float x = from;
            for (int i = 0; i < 2000; ++i)
            {
                const float d = to - x; x += std::clamp (d, -0.002f, 0.002f);
                t.update ({ x, 1.0f, i == 0, hop });
            }
            return fsMinor.noteOfDegree (t.noteDegree());
        };
        const int a = settle (57.0f, 58.009f), b = settle (57.0f, 58.02f), c = settle (59.0f, 57.991f), d = settle (59.0f, 57.98f);
        report (a == 57 && b == 59 && c == 59 && d == 57, fmt ("note edge A3/B3 in F# minor: 58.009 holds %.0f, 58.02 takes %.0f; from above 57.991 holds %.0f, 57.98 takes %.0f", a, b, c, d));
    }
    {   // switch offsets on glides, both directions: within 4 cents up to 100 c/s, chromatic and scale
        double worst = 0.0, worstFast = 0.0;
        for (float v : { 10.0f, 33.3333f, 100.0f, 300.0f })
            for (float dir : { 1.0f, -1.0f })
            {
                NoteTuner t; t.setParams (tuning (chromatic, 0.0f, 0.0f));
                float x = dir > 0 ? 56.0f : 60.0f, before = x;
                int note = (int) x;
                for (int i = 0; i * hop * v < 400.0f; ++i, x += dir * v * hop * 0.01f)
                {
                    t.update ({ x, 1.0f, i == 0, hop });
                    const int now = chromatic.noteOfDegree (t.noteDegree());
                    if (now != note) { const double off = std::abs (100.0 * (x - 0.5 * (now + note))); (v > 200.0f ? worstFast : worst) = std::max (v > 200.0f ? worstFast : worst, off); note = now; }
                }
                (void) before;
            }
        report (worst <= 2.6 && worstFast <= 4.0, fmt ("glides at 10/33/100 c/s switch within %.2f c of the midpoint, at 300 c/s within %.2f c (1.0: 13)", worst, worstFast));
    }
    {   // natural: vibrato depth kept 90–110 % at ±15/30/60 c, note never flips; hard: under 15 %
        double lo = 9, hi = 0, flat = 0; int flips = 0;
        for (float depth : { 0.15f, 0.30f, 0.60f })
            for (float kept : { 1.0f, 0.0f })
            {
                if (kept == 0.0f && depth > 0.3f) continue;       // hard tuning at ±60 c around +20 c crosses the edge by design
                NoteTuner t; t.setParams (tuning (chromatic, 0.0f, kept));
                double s = 0, c = 0; int n = 0;
                for (int i = 0; i < 600; ++i)
                {
                    const double ph = 2 * pi * 5.5 * i * hop, m = 57.2 + depth * std::sin (ph);
                    const double y = m + t.update ({ (float) m, 1.0f, i == 0, hop });
                    if (i > 200) { s += (y - 57.0) * std::sin (ph); c += (y - 57.0) * std::cos (ph); ++n; }
                    flips += kept == 1.0f && i > 100 && t.trace().changed;
                }
                const double a = 2.0 * std::hypot (s, c) / n / depth;
                if (kept == 1.0f) { lo = std::min (lo, a); hi = std::max (hi, a); } else flat = std::max (flat, a);
            }
        report (lo > 0.90 && hi < 1.10 && flat < 0.15 && flips == 0, fmt ("vibrato at 5.5 Hz: natural keeps %.2f-%.2f of it with %.0f flips, hard leaves %.3f", lo, hi, flips, flat));
    }
    {   // a semitone step is followed at once, in both styles
        int worst = 0;
        for (float kept : { 0.0f, 1.0f })
            for (float st : { 1.0f, -1.0f, 2.0f, -12.0f })
            {
                NoteTuner t; t.setParams (tuning (chromatic, 0.0f, kept));
                int frames = -1;
                for (int i = 0; i < 200; ++i)
                {
                    const float m = i < 100 ? 57.25f : 57.25f + st;
                    const float y = m + t.update ({ m, 1.0f, i == 0, hop });
                    if (i >= 100 && frames < 0 && std::abs (y - (57.0f + st)) < 0.1f) frames = i - 100;
                }
                worst = std::max (worst, frames < 0 ? 999 : frames);
            }
        report (worst <= 2, fmt ("steps of -12...+2 st land on the new note within %.0f ms of the analysis", worst * 5.0));
    }
    {   // flex: full strength at 0, exactly nothing outside a tenth of the half-gap at 100 %
        NoteTuner t; auto p = tuning (chromatic, 0.0f, 0.0f); p.flex = 1.0f; t.setParams (p);
        float far = 0, near = 0;
        for (int i = 0; i < 50; ++i) far = t.update ({ 60.20f, 1.0f, i == 0, hop });
        for (int i = 0; i < 50; ++i) near = t.update ({ 60.02f, 1.0f, i == 0, hop });
        report (std::abs (far) < 1e-5f && std::abs (near + 0.02f) < 1e-4f, fmt ("flex 100 %%: 20 c off is left alone (%.4f), 2 c off corrected (%.4f)", far, near));
    }
    {   // an empty scale never leaves the tuner without a note
        NoteTuner t; auto p = tuning (Scale {}, 0.0f, 0.0f); t.setParams (p);
        const float c = t.update ({ 57.3f, 1.0f, true, hop });
        const float d = t.update ({ std::nanf (""), 1.0f, false, hop });
        report (std::abs (c + 0.3f) < 1e-4f && d == 0.0f, "an empty scale falls back to chromatic; a broken pitch gives no correction");
    }

    // ------------------------------------------------------------------------------ audio
    const double fs = 48000.0;
    const auto a57 = vowel (fs, 1.6, [] (double t) { return midiToHz (57.3f + 0.1f * (float) std::sin (2 * pi * 0.7 * t)); }, 'a');
    const std::vector<float> none (a57.size(), 0.0f);
    {   // stereo survives: opposite polarity, one side only, two different sides
        auto neg = a57; for (auto& v : neg) v = -v;
        const auto mono = render (a57, a57, fs, hard()), inv = render (a57, neg, fs, hard()), left = render (a57, none, fs, hard()), right = render (none, a57, fs, hard());
        double anti = 0, leak = 0;
        for (size_t i = 0; i < a57.size(); ++i) { anti = std::max (anti, (double) std::abs (inv.l[i] + inv.r[i])); leak = std::max ({ leak, (double) std::abs (left.r[i]), (double) std::abs (right.l[i]) }); }
        const double g = rmsDb (inv.l, 24000, 70000) - rmsDb (mono.l, 24000, 70000);
        report (anti == 0.0 && leak == 0.0 && std::abs (g) < 1.0, fmt ("opposite polarity: L + R = %.1g, level %+.2f dB against mono (1.0: silent); one-sided input leaks %.1g", anti, g, leak));
        report (std::abs (medianMidi (aligned (inv.l, inv.latency), fs, 0.4, 1.5) - 57.0) < 0.03 && std::abs (medianMidi (aligned (left.l, left.latency), fs, 0.4, 1.5) - 57.0) < 0.03,
                "opposite-polarity and one-sided voices are tuned to A3");
    }
    {   // nothing to correct → the input, sample for sample; unvoiced sound → untouched
        const auto x = vowel (fs, 1.2, [] (double t) { return 200.0 + 30.0 * t; }, 'e');
        LeadParams p; p.tune = tuning (chromatic, 0.0f, 1.0f); p.tune.amount = 0.0f;
        const auto y = render (x, x, fs, p);
        double e = 0, s = 1e-30;
        for (size_t i = 0; i + (size_t) y.latency < x.size(); ++i) { const double d = y.l[i + (size_t) y.latency] - x[i]; e += d * d; s += (double) x[i] * x[i]; }
        const auto n = noise (fs, 0.8, -20.0, 3);
        const auto z = render (n, n, fs, hard());
        double worst = 0; for (size_t i = 0; i + (size_t) z.latency < n.size(); ++i) worst = std::max (worst, (double) std::abs (z.l[i + (size_t) z.latency] - n[i]));
        report (10 * std::log10 (s / (e + 1e-30)) > 60.0, fmt ("running without correction rebuilds the voice in place: SNR %.0f dB at the reported latency", 10 * std::log10 (s / (e + 1e-30))));
        report (worst == 0.0, fmt ("noise and consonants pass bit-exact (largest difference %.1g)", worst));
    }
    {   // pure tones stay pure at every rate
        double worst = -200;
        for (double rate : { 44100.0, 48000.0, 96000.0 })
            for (float m : { 45.0f, 57.0f, 69.0f, 81.0f })
            {
                const auto x = sine (rate, 1.4, [m] (double) { return midiToHz (m + 0.3f); });
                worst = std::max (worst, impurityDb (render (x, x, rate, hard()).l, rate, (size_t) (0.8 * rate), midiToHz (m)));
            }
        report (worst < -48.0, fmt ("sines 30 c sharp, tuned, 44.1/48/96 kHz: worst residual %.1f dB (gate -48; 1.0: -37)", worst));
    }
    {   // bass: 31 … 82 Hz on the note at the same latency
        int ok = 0, n = 0;
        for (auto type : { InputType::automatic, InputType::bassInstrument })
            for (float f : { 31.0f, 32.7f, 41.2f, 55.0f, 60.0f, 64.9f, 70.0f, 82.4f })
            {
                const float note = std::round (hzToMidi (f));
                const auto x = harmonic (fs, 2.2, [note] (double) { return midiToHz (note + 0.25f); }, { 1.0, 0.8, 0.6, 0.4, 0.3, 0.2 });
                const auto y = aligned (render (x, x, fs, hard(), type).l, 1493);
                PitchDetector::Config c; c.minHz = 27.0f;
                std::vector<double> m;
                for (const auto& q : analyse (y, fs, 512, c)) if (q.centreSample > 40000 && q.centreSample < 90000 && q.f0Hz > 0) m.push_back (hzToMidi (q.f0Hz));
                std::sort (m.begin(), m.end());
                ++n; ok += ! m.empty() && std::abs (m[m.size() / 2] - note) < 0.05;
            }
        report (ok == n, fmt ("bass 31-82 Hz sung 25 c sharp: %.0f of %.0f held notes in tune (Auto and Bass Instrument)", ok, n));
    }
    {   // transpose lands on pitch and keeps level
        double worst = 0, lvl = 0;
        for (float st : { -12.0f, -5.0f, -1.0f, 1.0f, 5.0f, 7.0f, 12.0f })
        {
            auto p = hard(); p.transposeSemis = st;
            const auto y = render (a57, a57, fs, p);
            worst = std::max (worst, 100.0 * std::abs (medianMidi (aligned (y.l, y.latency), fs, 0.4, 1.5) - 57.0 - st));
            lvl = std::max (lvl, std::abs (rmsDb (y.l, 30000, 74000) - rmsDb (a57, 30000 - 1493, 74000 - 1493)));
        }
        report (worst < 2.0 && lvl < 1.0, fmt ("tuned lead transposed -12...+12 st: worst pitch error %.2f c, level %.2f dB", worst, lvl));
    }
    {   // cutting the audio differently changes nothing; a reset instance repeats itself
        const auto x = vowel (fs, 1.0, [] (double t) { return 180.0 + 60.0 * t + 4.0 * std::sin (2 * pi * 5 * t); }, 'i');
        std::vector<float> r (x.size()); for (size_t i = 0; i < x.size(); ++i) r[i] = 0.6f * x[i] + 0.2f * (i > 40 ? x[i - 40] : 0.0f);
        auto p = hard(); p.tune.retuneMs = 12.0f; p.transposeSemis = 3.0f;
        const auto ref = render (x, r, fs, p);
        bool same = true;
        for (int b : { 1, 7, 31, 63, 127, 511, 2048 }) { const auto y = render (x, r, fs, p, InputType::automatic, [b] { return b; }); same = same && y.l == ref.l && y.r == ref.r; }
        std::mt19937 rng (4);
        const auto y = render (x, r, fs, p, InputType::automatic, [&rng] { return (int) (rng() % 700); });      // includes empty blocks
        same = same && y.l == ref.l && y.r == ref.r;
        TuneEngine e; e.prepare (fs);
        render (a57, none, fs, p, InputType::automatic, [] { return 100; }, &e);
        const auto again = render (x, r, fs, p, InputType::automatic, [] { return 256; }, &e);
        report (same, "blocks of 1, 7, 31, 63, 127, 511, 2048 and irregular sizes give identical samples");
        report (again.l == ref.l && again.r == ref.r, "after reset an instance repeats a fresh one exactly");
    }
    {   // hostile input: bounded loops, no read past the newest sample, finite output
        std::uint32_t guards = 0; std::int64_t late = 0; bool finite = true;
        std::mt19937 rng (9);
        std::vector<std::vector<float>> xs { noise (fs, 0.5, -3.0, 1), std::vector<float> (24000, 0.5f), std::vector<float> (24000, 0.0f), std::vector<float> (24000, 1e-30f) };
        { std::vector<float> v (24000); for (size_t i = 0; i < v.size(); ++i) v[i] = (i & 1) ? 1.0f : -1.0f; xs.push_back (v); for (auto& s : v) s = (float) (rng() % 1000 < 3); xs.push_back (v); }
        { std::vector<float> v; for (int k = 0; k < 40; ++k) { const auto q = vowel (fs, 0.02 + 0.001 * (rng() % 30), [f = 60.0 + rng() % 1300] (double) { return f; }, 'a'); v.insert (v.end(), q.begin(), q.end()); } xs.push_back (v); }
        for (double rate : { 44100.0, 192000.0 })
            for (const auto& x : xs)
                for (float f : { 0.0f, -12.0f, 12.0f })
                {
                    auto p = hard(); p.formantSemis = f; p.transposeSemis = -2.0f * f;
                    const auto y = render (x, x, rate, p, f < 0 ? InputType::bassInstrument : InputType::automatic);
                    guards += y.guards; late += y.late;
                    for (float s : y.l) finite = finite && std::isfinite (s) && std::abs (s) < 30.0f;
                }
        report (guards == 0 && late == 0 && finite, fmt ("noise, DC, clicks, note soup, formant and pitch at the limits: loop guards hit %.0f times, reads refused %.0f, all finite", guards, (double) late));
    }
    {   // latency is the one 1.0 reports, at every rate
        bool ok = true;
        for (double r : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 }) { TuneEngine e; e.prepare (r); HarmonyEngine o; o.prepare (r); ok = ok && e.latency() == o.latency(); }
        report (ok, "latency equals engine 1's at every sample rate");
    }

    // ------------------------------------------------------------------------------ harmonies
    {
        auto harmony = [&] (bool tune, IntervalMode mode, int steps, float midi)
        {
            TuneEngine e; e.prepare (fs);
            HarmonyEngineParams hp; hp.scale = Scale::make (0, ScaleType::major); hp.naturalness = 0.0f; hp.glideMs = 0.0f; e.setParams (hp);
            LeadParams lp; lp.tune = tuning (hp.scale, 0.0f, 0.0f); lp.tune.on = tune; e.setLead (lp);
            HarmonyVoiceParams v; v.on = true; v.interval.mode = mode; v.interval.steps = steps; e.setVoice (0, v);
            const auto x = vowel (fs, 1.2, [midi] (double) { return midiToHz (midi); }, 'a');
            std::vector<float> l (x.size(), 0.0f), r (x.size(), 0.0f), a (x.size()), b (x.size());
            e.process (x.data(), x.data(), l.data(), r.data(), a.data(), b.data(), (int) x.size(), [] (const PitchFrame&, const TuneEngine&) {});
            return medianMidi (l, fs, 0.5, 1.15);
        };
        const double c = harmony (false, IntervalMode::scaleSteps, 2, 60.0f), d = harmony (false, IntervalMode::scaleSteps, 2, 62.0f), b = harmony (false, IntervalMode::scaleSteps, 2, 59.0f);
        report (std::abs (c - 64) < 0.03 && std::abs (d - 65) < 0.03 && std::abs (b - 62) < 0.03, fmt ("thirds above C4, D4, B3 in C major: %.2f, %.2f, %.2f (E4 64, F4 65, D4 62)", c, d, b));
        const double t = harmony (true, IntervalMode::scaleSteps, 2, 60.3f), s = harmony (true, IntervalMode::semitones, 7, 60.3f), u = harmony (false, IntervalMode::semitones, 7, 60.3f);
        report (std::abs (t - 64) < 0.03 && std::abs (s - 67) < 0.03 && std::abs (u - 67.3) < 0.03, fmt ("with the lead tuned harmonies sit on the tuned note once: %.2f (64), +7 st %.2f (67); tuning off keeps the singer: %.2f (67.30)", t, s, u));
    }
    {   // a voice switched on in mid-note starts clean; switched-off voices leave the work list
        TuneEngine e; e.prepare (fs);
        HarmonyVoiceParams v; v.on = false;
        std::vector<float> l (a57.size(), 0.0f), r = l, a = l, b = l;
        float peak = 0; bool idle = true;
        for (size_t i = 0; i + 480 <= a57.size(); i += 480)
        {
            const size_t k = i / 480; const bool on = k > 60 && (k / 5) % 2 == 0;
            if (k < 60) idle = idle && e.runningVoices() == 0;
            v.on = on; for (int q = 0; q < 16; ++q) { v.interval.steps = q % 5 - 2; e.setVoice (q, v); }
            e.process (&a57[i], &a57[i], &l[i], &r[i], &a[i], &b[i], 480, [] (const PitchFrame&, const TuneEngine&) {});
        }
        for (float s : l) peak = std::max (peak, std::isfinite (s) ? std::abs (s) : 1e9f);
        report (idle && peak < 6.0f, fmt ("16 voices toggled every 50 ms: finite, peak %.2f; none runs while all are off", peak));
    }

    // ------------------------------------------------------------------------------ input types
    {
        auto track = [&] (const std::vector<float>& x, InputType type, double truth)
        {
            PitchTracker t; t.setInputType (type); t.prepare (fs);
            int right = 0, n = 0, at = 0;
            for (float s : x) { ++at; t.push (s, [&] (const TrackFrame& f) { if (at < 12000) return; ++n; right += f.pitch.voicing == Voicing::voiced && std::abs (cents (f.pitch.f0Hz, truth)) < 50.0; }); }
            return 100.0 * right / std::max (1, n);
        };
        double worst = 100;
        for (int ty = 0; ty < (int) InputType::count; ++ty)
            for (float m : { 40.0f, 48.0f, 57.0f, 66.0f, 76.0f, 82.0f }) worst = std::min (worst, track (vowel (fs, 0.8, [m] (double) { return midiToHz (m); }, 'a'), (InputType) ty, midiToHz (m)));
        report (worst > 90.0, fmt ("clean notes E2-A#5 under every input type, right or wrong: at least %.0f %% of frames correct", worst));
        // open octaves, the wrong one outside the type's range
        auto odd = [&] (double f, double w) { return harmonic (fs, 1.0, [f] (double) { return f; }, { w, 1.0, 0.8 * w, 0.5, 0.4 * w, 0.3 }); };
        const double hi = midiToHz (74.0f), lo = midiToHz (57.0f);
        const double a0 = track (odd (hi, 0.09), InputType::automatic, hi), a1 = track (odd (hi, 0.09), InputType::altoTenor, hi);
        const double b0 = track (odd (lo, 0.09), InputType::automatic, lo), b1 = track (odd (lo, 0.09), InputType::lowMale, lo);
        report (a1 > a0 + 30.0 && b1 >= b0 - 1.0 && a1 > 80.0, fmt ("weak odd partials: Alto/Tenor finds D5 in %.0f %% of frames (Auto %.0f), Low Male A3 in %.0f %% (Auto %.0f)", a1, a0, b1, b0));
    }
}
