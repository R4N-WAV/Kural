#include "LinkedPsola.h"
#include "Simd.h"
#include <algorithm>
#include <cmath>

namespace kural::dsp
{
namespace
{
constexpr double pi = 3.14159265358979323846;
size_t pow2 (double n) { size_t p = 1; while ((double) p < n) p <<= 1; return p; }
float hzOf (float midi) noexcept { return 440.0f * std::exp2 ((midi - 69.0f) / 12.0f); }
float midiOf (float hz) noexcept { return 69.0f + 12.0f * std::log2 (hz / 440.0f); }
float ease (double u) noexcept { const float x = (float) std::clamp (u, 0.0, 1.0); return 0.5f - 0.5f * std::cos (3.14159265f * x); }
constexpr int margin = GrainTables::taps / 2 + 2;
}

// =================================================================================== VocalHistory
void VocalHistory::prepare (double sampleRate)
{
    fs = sampleRate > 1000.0 ? sampleRate : 48000.0;
    lat = (int) std::ceil (2.0f * (float) (fs / 65.0f)) + 16;            // the same constant latency as engine 1
    pMax = (float) (fs / 30.0);
    pMin = (float) (fs / 1600.0);
    size = pow2 (lat + 6.0 * pMax + 2048 + 64);                          // latency, the oldest grain, a margin
    mask = (std::int64_t) size - 1;
    for (auto& b : buf) b.assign (size * 2, 0.0f);
    reset();
}
void VocalHistory::reset()
{
    for (auto& b : buf) std::fill (b.begin(), b.end(), 0.0f);
    tNow = lastStereo = -1;
}

// =================================================================================== CommandTrack
bool CommandTrack::sample (double t, double reach, PitchCommand& out) const noexcept
{
    if (count == 0) return false;
    const std::int64_t oldest = std::max<std::int64_t> (0, count - mask - 1);
    std::int64_t k = count - 1;
    while (k > oldest && (double) ring[(size_t) (k & mask)].at > t) --k;
    const auto& a = ring[(size_t) (k & mask)];
    const bool before = (double) a.at <= t, hasB = before && k + 1 < count;
    if (hasB)
    {
        const auto& b = ring[(size_t) ((k + 1) & mask)];
        const double span = (double) (b.at - a.at);
        const float u = span > 0.0 ? (float) ((t - (double) a.at) / span) : 1.0f;
        if (a.voiced && b.voiced && std::abs (a.midi - b.midi) < 1.0f)
        {
            out = u < 0.5f ? a : b;
            const float midi = a.midi + (b.midi - a.midi) * u;
            const float ta = a.midi + a.correction, tb = b.midi + b.correction;
            // the sung result moves smoothly while it stays on a note and steps when the note changes
            const float result = std::abs (tb - ta) < 0.3f ? ta + (tb - ta) * u : out.midi + out.correction;
            out.midi = midi;
            out.correction = result - midi;
            return true;
        }
        const double da = t - (double) a.at, db = (double) b.at - t;
        if (a.voiced && (! b.voiced || da <= db) && da <= reach) { out = a; return true; }
        if (b.voiced && db <= reach) { out = b; return true; }
        if (a.voiced && da <= reach) { out = a; return true; }
        return false;
    }
    out = a;
    return a.voiced && std::abs (t - (double) a.at) <= reach;
}

// =================================================================================== PeriodMarker
void PeriodMarker::prepare (const VocalHistory& h)
{
    fs = h.sampleRate();
    coarse = std::max (2, 2 * (int) std::lround (fs / 48000.0));
    ring.assign ((size_t) markMask + 1, Mark {});
    reset();
}
void PeriodMarker::reset()
{
    for (auto& s : segs) s = Segment {};
    segCount = markCount = wake = 0;
    scan = lastPos = 0.0;
    lastPeriod = 0.0f;
    cover[0] = cover[1] = coverSum = 0.0f;
    run = coverBusy = false;
    blind = 0;
    guards = 0;
}
void PeriodMarker::add (double pos, float period, float tone) noexcept
{
    ring[(size_t) (markCount++ & markMask)] = { pos, period, tone, segCount - 1 };
    lastPos = pos; lastPeriod = period; lastTone = tone;
}
void PeriodMarker::open (double pos, float period, float tone, std::int64_t tOut) noexcept
{
    auto& s = segs[(size_t) (segCount & segMask)];
    s = Segment {};
    s.id = segCount; s.firstMark = markCount; s.start = s.end = pos; s.open = true;
    s.fadeInLen = std::clamp ((double) period, 0.002 * fs, 0.008 * fs);
    s.fadeIn = std::max (pos - 0.5 * s.fadeInLen, (double) tOut + 1.0);   // never into output already sent
    ++segCount;
    // the grains before the first mark only fill the cross-fade; they read whatever was there
    add (pos - 2.0 * period, period, tone);
    add (pos - period, period, tone);
    add (pos, period, tone);
    run = true; blind = 0; coverBusy = true;
}
void PeriodMarker::close (std::int64_t tOut) noexcept
{
    auto& s = segs[(size_t) ((segCount - 1) & segMask)];
    const double end = lastPos;
    const float p = lastPeriod;
    s.end = end; s.open = false;
    s.fadeOutLen = std::clamp ((double) p, 0.002 * fs, 0.008 * fs);
    s.fadeOut = std::max (end + 0.25 * p, (double) tOut + 1.0);
    add (end + p, p, lastTone);
    add (end + 2.0 * p, p, lastTone);
    lastPos = end;
    run = false;
}

// best lag near `period` between the period around `from` and the one after it; returns the normalised correlation
float PeriodMarker::align (const VocalHistory& h, double from, float period, float range, double& lag, float* tone) const noexcept
{
    const int len = std::max (16, (int) std::lround (period)), search = std::max (2, (int) (range * period));
    const std::int64_t c = (std::int64_t) std::llround (from), first = c + (std::int64_t) std::lround (period) - search;
    // centred on the marks when the input is there, otherwise as late as it allows
    const std::int64_t offset = std::min<std::int64_t> (-len / 2, h.now() - (first + 2 * search + 1) - len);
    const float* a = h.from (2, c + offset);
    const float* b = h.from (2, first + offset);
    const double ea = simd::dot (a, a, len);
    lag = period;
    if (tone != nullptr) *tone = 0.0f;
    if (ea < 1e-10) return 0.0f;
    if (tone != nullptr)
    {
        // self-similarity an eighth of a period on: a sine gives 1 here, every partial above it raises it
        const int k = std::max (1, len / 8);
        const double r = (1.0 - simd::dot (a, a + k, len) / std::max (1e-12, 0.5 * (ea + simd::dot (a + k, a + k, len))))
                         / (1.0 - std::cos (2.0 * pi * k / period));
        const float u = std::clamp ((float) (r - 1.10) / 0.5f, 0.0f, 1.0f);
        *tone = 1.0f - u * u * (3.0f - 2.0f * u);
    }
    double eb = simd::dot (b, b, len);
    const int total = 2 * search + 1;
    // coarse grid, then every lag around the best one
    auto value = [&] (int k, double e) { const double d = ea * e; return d > 1e-18 ? (float) (simd::dot (a, b + k, len) / std::sqrt (d)) : 0.0f; };
    int best = 0;
    float bestV = -2.0f;
    for (int k = 0; k < total; ++k)
    {
        if (k % coarse == 0) { const float v = value (k, eb); if (v > bestV) { bestV = v; best = k; } }
        eb += (double) b[k + len] * b[k + len] - (double) b[k] * b[k];
        eb = std::max (eb, 0.0);
    }
    float v[3] = { -2.0f, bestV, -2.0f };
    auto full = [&] (int k) { return value (k, simd::dot (b + k, b + k, len)); };
    for (int guard = 0; guard < 2 * coarse; ++guard)         // climb to the top
    {
        v[0] = best > 0 ? full (best - 1) : -2.0f;
        v[2] = best + 1 < total ? full (best + 1) : -2.0f;
        if (v[0] > v[1] && v[0] >= v[2]) { --best; v[1] = v[0]; }
        else if (v[2] > v[1]) { ++best; v[1] = v[2]; }
        else break;
    }
    double off = 0.0;
    const float den = v[0] - 2.0f * v[1] + v[2];
    if (v[0] > -1.5f && v[2] > -1.5f && den < -1e-9f) off = std::clamp (0.5 * (double) (v[0] - v[2]) / (double) den, -0.5, 0.5);
    lag = (double) (first - c) + best + off;
    return v[1];
}

bool PeriodMarker::step (const VocalHistory& h, const CommandTrack& t) noexcept
{
    // a mark is decided as late as the first grain that needs it allows, so the analysis has caught up
    const double now = (double) h.now(), D = h.latency();
    auto deadline = [&] (double pos, float p) { return pos + std::max (D - 1.5 * p - margin, 0.25 * p); };
    PitchCommand c;
    if (! run)
    {
        const bool voiced = t.sample (scan, 0.012 * fs, c);
        const float p = voiced ? std::clamp ((float) fs / hzOf (c.midi), h.minPeriod(), h.maxPeriod()) : (float) (0.005 * fs);
        const double late = deadline (scan, p);
        if ((double) t.newest() < scan + 0.012 * fs && now < late) { wake = h.now() + 16; return false; }
        if (! voiced) { scan += 0.002 * fs; return true; }
        const double need = scan + 0.5 * p + 1.12 * p + 2.0;
        if (now < need && now < late) { wake = h.now() + 16; return false; }
        double lag;
        float tone;
        if (align (h, scan, p, 0.12f, lag, &tone) > 0.6f)
        {
            // a third overlapping segment would share a lane with one that is still sounding
            if (segCount >= 2)
            {
                const auto& s = segs[(size_t) ((segCount - 2) & segMask)];
                if (scan - 2.0 * p < s.fadeOut + s.fadeOutLen + 2.0 * p && (double) h.outputTime() < s.fadeOut + s.fadeOutLen) { scan += 0.25 * p; return true; }
            }
            open (scan, (float) lag, tone, h.outputTime());
        }
        else scan += std::max (0.25 * p, 0.001 * fs);
        return true;
    }
    const float prevP = lastPeriod;
    if ((double) t.newest() < lastPos + prevP && now < deadline (lastPos + prevP, prevP)) { wake = h.now() + 8; return false; }
    // low notes need their marks before the analysis has reached them: the newest estimate then speaks for them
    const bool heard = t.sample (std::min (lastPos + prevP, std::max (lastPos, (double) t.newest())), 0.012 * fs, c);
    float p = heard ? std::clamp ((float) fs / hzOf (c.midi), h.minPeriod(), h.maxPeriod()) : prevP;
    if (now < lastPos + 1.65 * p + 2.0 && now < deadline (lastPos + p, p)) { wake = h.now() + 4; return false; }
    if (now < lastPos + 0.6 * p) { wake = h.now() + 4; return false; }
    double lag = p;
    float tone = 0.0f;
    float sim = align (h, lastPos, p, heard ? 0.12f : 0.15f, lag, &tone);
    if (sim < 0.7f && std::abs (p / prevP - 1.0f) > 0.15f)
    {
        // the analysis says another period: trust the waveform if the old one still fits
        double lag2;
        const float sim2 = align (h, lastPos, prevP, 0.12f, lag2);
        if (sim2 > sim + 0.05f && sim2 > 0.7f) { sim = sim2; lag = lag2; }
    }
    blind = heard ? 0 : blind + (int) lag;
    // a leap in period is a new note: it gets its own segment, never one odd-sized step
    const bool leap = lag > 1.35 * prevP || lag < 0.74 * prevP;
    if (leap || sim < (heard ? 0.55f : 0.8f) || blind > (int) (0.03 * fs))
    {
        close (h.outputTime());
        scan = lastPos + 0.5 * lastPeriod;
        return true;
    }
    add (lastPos + lag, (float) lag, tone);
    segs[(size_t) ((segCount - 1) & segMask)].end = lastPos;
    return true;
}

void PeriodMarker::advance (const VocalHistory& h, const CommandTrack& t) noexcept
{
    if (h.now() >= wake)
    {
        int guard = 0;
        while (guard < 32 && step (h, t)) ++guard;
        if (guard == 32) ++guards;                           // carries on with the next sample
    }
    if (! coverBusy) return;
    // cross-fade weights at the output time
    const double tOut = (double) h.outputTime();
    cover[0] = cover[1] = 0.0f;
    bool busy = run;
    for (std::int64_t id = std::max<std::int64_t> (0, segCount - 3); id < segCount; ++id)
    {
        const auto& s = segs[(size_t) (id & segMask)];
        if (tOut < s.fadeIn) { busy = true; continue; }
        float w = tOut >= s.fadeIn + s.fadeInLen ? 1.0f : ease ((tOut - s.fadeIn) / s.fadeInLen);
        if (! s.open)
        {
            if (tOut >= s.fadeOut + s.fadeOutLen) continue;
            busy = true;
            if (tOut > s.fadeOut) w *= 1.0f - ease ((tOut - s.fadeOut) / s.fadeOutLen);
        }
        cover[id & 1] = std::max (cover[id & 1], w);
    }
    coverSum = cover[0] + cover[1];
    if (coverSum > 1.0f) { cover[0] /= coverSum; cover[1] /= coverSum; coverSum = 1.0f; }
    coverBusy = busy;
}

// ==================================================================================== GrainTables
int GrainTables::bandFor (float step) noexcept { return step <= 1.02f ? 0 : std::clamp ((int) std::ceil (4.0f * std::log2 (step)), 1, bands - 1); }

void GrainTables::prepare()
{
    table.assign ((size_t) bands * (phases + 1) * taps, 0.0f);
    for (int b = 0; b < bands; ++b)
    {
        const double cut = (b == 0 ? 0.96 : 0.92) * std::exp2 (-0.25 * b);          // relative to Nyquist
        for (int p = 0; p <= phases; ++p)
        {
            const double frac = (double) p / phases;
            double sum = 0.0, c[taps];
            for (int k = 0; k < taps; ++k)
            {
                const double x = (double) (k - taps / 2 + 1) - frac;               // tap k reads sample k − 5
                const double s = std::abs (x) < 1e-12 ? cut : std::sin (pi * cut * x) / (pi * x);
                const double u = x / (0.5 * taps), a = 1.0 - u * u;
                double i0 = 1.0, term = 1.0;                                        // Kaiser window, β = 6
                const double z = a > 0.0 ? 9.0 * a : 0.0;                           // (β/2)²·(1 − u²)
                for (int m = 1; m < 24; ++m) { term *= z / (double) (m * m); i0 += term; }
                c[k] = a > 0.0 ? s * i0 : 0.0;
                sum += c[k];
            }
            for (int k = 0; k < taps; ++k) table[(size_t) ((b * (phases + 1) + p) * taps + k)] = (float) (c[k] / sum);
        }
    }
}
void GrainTables::neutral (float frac, float* c) const noexcept
{
    const float x = frac * phases;
    const int p = std::min ((int) x, phases - 1);
    const float u = x - (float) p;
    const float* a = table.data() + (size_t) p * taps;
    for (int k = 0; k < taps; ++k) c[k] = a[k] + (a[k + taps] - a[k]) * u;
}

// ===================================================================================== GrainVoice
template <int Ch>
void GrainVoice<Ch>::prepare (const VocalHistory& h, const GrainTables& t)
{
    tables = &t;
    fs = h.sampleRate();
    const size_t n = pow2 (5.0 * h.maxPeriod() + 64);                    // the widest grain (formant −12) ahead of the output
    acc.assign (n * 4, 0.0f);
    mask = (std::int64_t) n - 1;
    const size_t w = (size_t) (4.2f * h.maxPeriod()) + 64;
    win.assign (w, 0.0f);
    for (auto& r : read) r.assign (w, 0.0f);
    powCoef = 1.0f - (float) std::exp (-1.0 / (0.040 * fs));
    gainCoef = 1.0f - (float) std::exp (-1.0 / (0.060 * fs));
    reset();
}
template <int Ch>
void GrainVoice<Ch>::reset()
{
    std::fill (acc.begin(), acc.end(), 0.0f);
    wake = 0; dirtyUntil = -1; segment = -1; markIndex = 0;
    ts = lastTs = 0.0; active = false;
    glided = settings.shift; spline = 0.0f; centre = 0.0f; centreRatio = 0.0f; lastRatio = 1.0f; lastCorrection = 0.0f;
    inPow = outPow = 0.0f; gain = 1.0f; servoMix = 0.0f;
    guards = 0; late = 0;
}

// power of the resynthesis against the original at the same time, both channels together; glides
template <int Ch>
void GrainVoice<Ch>::level (const VocalHistory& h, std::int64_t tOut, float cov, float& l, float& r) noexcept
{
    float x2;
    if constexpr (Ch == 2) { const float a = h.at (0, tOut), b = h.at (1, tOut); x2 = a * a + b * b; }
    else { const float a = h.at (2, tOut); x2 = a * a; }
    const float y2 = Ch == 2 ? l * l + r * r : l * l;
    inPow += (x2 * cov * cov - inPow) * powCoef;
    outPow += (y2 - outPow) * powCoef;
    if (outPow > 1e-10f && cov > 0.5f) gain += (std::clamp (std::sqrt (inPow / outPow), 0.25f, 4.0f) - gain) * gainCoef;
    const float g = 1.0f + (gain - 1.0f) * servoMix;
    l *= g; r *= g;
}

template <int Ch>
void GrainVoice<Ch>::lay (const VocalHistory& h, int laneIndex, double source, double at, float period, float formant, float splineMix, float g,
                          std::int64_t tOut) noexcept
{
    const double half = (splineMix > 0.0f ? 1.5 : 1.0) * period / formant;
    const std::int64_t first = std::max (tOut, (std::int64_t) std::ceil (at - half)), last = (std::int64_t) std::floor (at + half);
    const int n = (int) std::min<std::int64_t> (last - first + 1, (std::int64_t) win.size());
    if (n <= 0) return;

    // window
    {
        const float inv = formant / period, u0 = (float) (((double) first - at) * formant / period);
        float* w = win.data();
        const float gh = g * (1.0f - splineMix), gs = g * splineMix;
        if (splineMix <= 0.0f)
        {
            if (settings.kernel == 1)
                for (int i = 0; i < n; ++i) w[i] = g * std::max (0.0f, 1.0f - std::abs (u0 + inv * (float) i));
            else                                             // Hann: cos² of half the angle, by a polynomial good to 1e-6
                for (int i = 0; i < n; ++i)
                {
                    const float u = std::min (1.0f, std::abs (u0 + inv * (float) i)), v = u * u;
                    const float c = 1.0f + v * (-1.2337005f + v * (0.25366950f + v * (-0.020863481f + v * (0.00091926f - v * 0.0000252f))));   // cos(πu/2)
                    w[i] = g * c * c;
                }
        }
        else
            for (int i = 0; i < n; ++i)
            {
                const float u = std::abs (u0 + inv * (float) i);
                const float a = std::max (0.0f, 1.5f - u), b = std::max (0.0f, 0.5f - u);
                const float s = 0.5f * a * a - 1.5f * b * b;                          // quadratic B-spline, unit area
                const float q = std::min (1.0f, u), v = q * q;
                const float c = 1.0f + v * (-1.2337005f + v * (0.25366950f + v * (-0.020863481f + v * (0.00091926f - v * 0.0000252f))));
                w[i] = gs * s + gh * c * c;
            }
    }

    const double src = source + ((double) first - at) * formant;
    const double lastRead = source + ((double) (first + n - 1) - at) * formant + GrainTables::taps / 2 + 1;
    if (lastRead > (double) h.now()) { ++late; return; }                                // cannot happen by construction; never read the future
    const bool mono = Ch == 1 || h.monoSince ((std::int64_t) std::floor (src) - GrainTables::taps);
    const int channels = Ch == 1 || mono ? 1 : 2;
    for (int c = 0; c < channels; ++c)
    {
        const int ch = Ch == 1 ? 2 : c;
        float* y = read[c].data();
        const double fl = std::floor (src);
        const auto i0 = (std::int64_t) fl;
        const float frac = (float) (src - fl);
        if (formant == 1.0f)
        {
            if (frac < 1.0e-4f || frac > 0.9999f)
            {
                const float* x = h.from (ch, i0 + (frac > 0.5f ? 1 : 0));
                std::copy (x, x + n, y);
            }
            else
            {
                float t[GrainTables::taps];
                tables->neutral (frac, t);
                simd::fir (h.from (ch, i0 - GrainTables::taps / 2 + 1), t, GrainTables::taps, y, n);
            }
        }
        else
        {
            const float* x = h.from (ch, i0 - GrainTables::taps / 2 + 1);
            const int band = GrainTables::bandFor (formant);
            double pos = src - fl;
            for (int i = 0; i < n; ++i, pos += formant)
            {
                const int k = (int) pos;
                y[i] = simd::dot (x + k, tables->at (band, (float) (pos - k)), GrainTables::taps);
            }
        }
    }
    const float* w = win.data();
    const float* a = read[0].data();
    const float* b = channels == 2 ? read[1].data() : a;
    float* d = acc.data();
    const size_t m = (size_t) mask;
    size_t k = (size_t) (first & mask);
    for (int i = 0; i < n; ++i, k = (k + 1) & m)
    {
        d[4 * k + (size_t) laneIndex] += w[i] * a[i];
        d[4 * k + (size_t) laneIndex + 1] += w[i] * b[i];
    }
    dirtyUntil = std::max (dirtyUntil, first + n);
}

template <int Ch>
void GrainVoice<Ch>::schedule (const VocalHistory& h, const CommandTrack& t, const PeriodMarker& m, std::int64_t tOut) noexcept
{
    const float formant = std::abs (settings.formant) < 0.005f ? 1.0f : std::exp2 (std::clamp (settings.formant, -12.0f, 12.0f) / 12.0f);
    for (int guard = 0; ; ++guard)
    {
        if (guard == 64) { ++guards; return; }
        if (! active)
        {
            // the oldest segment not played yet
            std::int64_t id = std::max (segment + 1, m.segments() - 8);
            if (id < 0) id = 0;
            while (id < m.segments() && ! m.segment (id).open && m.segment (id).fadeOut + m.segment (id).fadeOutLen < (double) tOut) ++id;
            if (id >= m.segments()) { segment = std::max (segment, id - 1); wake = tOut + 4; return; }
            segment = id;
            markIndex = m.segment (id).firstMark;
            // a late start picks up at the mark nearest to the output
            while (markIndex + 1 < m.marks() && m.mark (markIndex + 1).segment == id && m.mark (markIndex + 1).pos < (double) tOut - m.mark (markIndex).period) ++markIndex;
            ts = m.mark (markIndex).pos;
            centre = 0.0f; centreRatio = 0.0f;
            active = true;
        }
        const Segment& seg = m.segment (segment);
        // marks that may be read now: a grain reaches one (Hann) or one and a half (spline) periods past its mark
        auto usable = [&] (std::int64_t i, float reach) { const Mark& k = m.mark (i); return k.pos + (reach + std::max (0.0f, centre)) * k.period + margin <= (double) h.now(); };
        const double content = ts - centre * m.mark (markIndex).period;
        const float reach = spline > 0.0f ? 1.5f : 1.0f;
        while (markIndex + 1 < m.marks() && m.mark (markIndex + 1).segment == segment && m.mark (markIndex + 1).pos <= content && usable (markIndex + 1, reach)) ++markIndex;
        while (markIndex > seg.firstMark && ! usable (markIndex, reach)) --markIndex;
        const Mark& a = m.mark (markIndex);
        const float P = std::clamp (a.period, 8.0f, h.maxPeriod());
        const double half = reach * P / formant;
        if (ts - half > (double) tOut) { wake = (std::int64_t) std::ceil (ts - half); return; }
        if (! seg.open && content > seg.end + 1.25 * P) { active = false; wake = tOut; continue; }

        const bool hasNext = markIndex + 1 < m.marks() && m.mark (markIndex + 1).segment == segment;
        const Mark& b = hasNext ? m.mark (markIndex + 1) : a;
        const float gap = hasNext ? (float) (b.pos - a.pos) : P;

        // glide of the voice's own shift, by the time since the last grain
        if (settings.glideMs > 0.0f && centreRatio != 0.0f)
            glided += (settings.shift - glided) * (1.0f - std::exp (-(float) std::max (0.0, ts - lastTs) / (0.001f * settings.glideMs * (float) fs)));
        else glided = settings.shift;
        lastTs = ts;

        // output period: the commanded pitch at this instant; the kept share of the period-to-period motion rides on it
        PitchCommand c;
        float move;                                           // semitones, output against input
        double T;
        if (t.sample (content, 0.03 * fs, c)) lastCorrection = c.correction; else c.voiced = false;
        const float sung = midiOf ((float) fs / gap);
        if (c.voiced && std::abs (sung - c.midi) < 1.0f)
        {
            move = c.correction + glided + (c.motion - 1.0f) * (sung - c.midi);
        }
        else move = lastCorrection + glided;
        const bool lead = markIndex < seg.firstMark + 2;       // grains under the fade-in, before the first real mark:
        if (lead) move = 0.0f;                                 // unshifted, so the segment starts in step with the input
        T = std::abs (move) < 2.0e-5f ? (hasNext ? b.pos - a.pos : (double) P) : gap * std::exp2 (-move / 12.0f);
        const float ratio = std::exp2 (move / 12.0f);

        // window: the spline on pure tones while the shift is small and formants stay; moves over four grains at least
        const bool fits = settings.kernel == 2 && formant == 1.0f && P < 0.5f * (float) h.latency();
        const float limit = spline > 0.0f ? 1.0f : 0.9f;
        const float aim = lead ? lastCorrection + settings.shift : move;
        const float want = fits && std::abs (aim) <= limit ? a.tone : 0.0f;
        const bool fresh = centreRatio == 0.0f && ! lead;
        const float splineWas = spline;
        spline = lead ? want : spline + std::clamp (want - spline, -0.25f, 0.25f);
        if (spline < 0.01f) spline = 0.0f;
        if (spline > 0.0f && splineWas == 0.0f && ! usable (markIndex, 1.5f) && markIndex == seg.firstMark) spline = 0.0f;

        // where in the period the grain sits: kept unless the interval changes
        if (settings.centring && ! lead && std::abs (move) > 0.1f && (fresh || centreRatio == 1.0f
            // correction alone moves the interval all the time; the best point hardly depends on it, and moving costs more
            || std::abs (12.0f * std::log2 (ratio / centreRatio)) > (std::abs (glided) > 0.5f ? 0.75f : 2.0f)))
        {
            const float cf = chooseCentre (h, fresh && hasNext ? b : a, ratio, formant);      // at a start: one period in
            ts += (double) (cf - centre) * P;                  // the pulses stay where they were
            centre = cf;
            centreRatio = ratio;
        }
        else if (fresh) centreRatio = 1.0f;

        float alpha = 0.0f;
        const double at = ts - centre * P;
        if (hasNext && b.pos > a.pos && usable (markIndex + 1, spline > 0.0f ? 1.5f : 1.0f)) alpha = (float) std::clamp ((at - a.pos) / (b.pos - a.pos), 0.0, 1.0);
        if (std::abs (at - a.pos) < 1.0e-3) alpha = 0.0f;
        const float g = (float) std::min (T * formant / P, 8.0);   // unit area per output period: amplitude kept
        const int laneIndex = (int) (segment & 1) * 2;
        if (alpha < 0.999f) lay (h, laneIndex, a.pos + centre * P, ts, P, formant, spline, g * (1.0f - alpha), tOut);
        if (alpha > 0.001f) lay (h, laneIndex, b.pos + centre * P, ts, P, formant, spline, g * alpha, tOut);

        // the level of shifted harmonics depends on the vowel: match the power, as engine 1 does
        const float servoWant = settings.servo ? std::clamp ((std::abs (move) - 0.1f) / 0.3f, 0.0f, 1.0f) * (1.0f - spline) : 0.0f;
        servoMix = std::abs (formant - 1.0f) > 0.02f && settings.servo ? 1.0f : servoWant;
        lastRatio = ratio;
        ts += std::max (T, 4.0);
    }
}

// Engine 1's rule (see Psola.cpp): of eight points in the period, the one whose first six output harmonics
// follow the input's envelope best. Same decision at a fraction of the cost: the grain is averaged down to
// 64 points per period first, and only this harmonic range is evaluated.
template <int Ch>
float GrainVoice<Ch>::chooseCentre (const VocalHistory& h, const Mark& a, float ratio, float formant) const noexcept
{
    constexpr int perPeriod = 64, span = 3 * perPeriod, K = 6, H = 10;
    const float P = std::clamp (a.period, 8.0f, h.maxPeriod());
    float g[span];                                             // −1.5 P … +1.5 P around the mark
    int have = span;
    {
        const double step = P / perPeriod, from = a.pos - 1.5 * P;
        const std::int64_t base = (std::int64_t) std::floor (from) - 2;
        const float* x = h.from (2, base);
        const auto room = (double) (h.now() - base - 2);
        const int box = std::max (1, (int) std::floor (step));
        for (int i = 0; i < span; ++i)
        {
            const double pos = from + (i + 0.5) * step - (double) base;
            if (pos + box >= room) { have = i; break; }
            float s = 0.0f;
            for (int k = 0; k < box; ++k)
            {
                const double q = pos + k - 0.5 * (box - 1);
                const int j = (int) q;
                const float u = (float) (q - j);
                s += x[j] + (x[j + 1] - x[j]) * u;
            }
            g[i] = s / (float) box;
        }
    }
    if (have < 2 * perPeriod + perPeriod / 2) return 0.0f;
    // magnitude of the windowed two-period grain centred at `c` (in points) at frequency f (harmonics of the input)
    auto mag = [&] (int c, float f)
    {
        const float w = 6.2831853f * f / perPeriod, cr = std::cos (w), ci = std::sin (w), hr = std::cos (3.14159265f / perPeriod), hi = std::sin (3.14159265f / perPeriod);
        float pr = 1.0f, pim = 0.0f, wr = 1.0f, wi = 0.0f, re = 0.0f, im = 0.0f;
        for (int i = 0; i < 2 * perPeriod; ++i)
        {
            const float v = (0.5f - 0.5f * wr) * g[c - perPeriod + i];
            re += v * pr; im -= v * pim;
            const float q = pr * cr - pim * ci; pim = pr * ci + pim * cr; pr = q;
            const float z = wr * hr - wi * hi; wi = wr * hi + wi * hr; wr = z;
        }
        return std::sqrt (re * re + im * im) + 1e-9f;
    };
    float env[H + 1] {};
    const int mid = span / 2;
    for (int k = 1; k <= H; ++k) env[k] = std::log (mag (mid, (float) k));
    auto envAt = [&] (float f)
    {
        if (f <= 1.0f) return env[1];
        if (f >= (float) H) return env[H];
        const int k = (int) f;
        return env[k] + (env[k + 1] - env[k]) * (f - (float) k);
    };
    float best = 0.0f, bestErr = 1e30f;
    for (int c = 0; c < 8; ++c)
    {
        const int at = mid + (c - 4) * perPeriod / 8;
        if (at + perPeriod > have) continue;
        float lg[K], mean = 0.0f;
        for (int k = 0; k < K; ++k)
        {
            const float f = (float) (k + 1) * ratio / formant;
            lg[k] = std::log (mag (at, f)) - envAt (f);
            mean += lg[k] / K;
        }
        float err = 0.0f;
        for (float v : lg) err += (v - mean) * (v - mean);
        if (err < bestErr) { bestErr = err; best = (float) (c - 4) / 8.0f; }
    }
    return best;
}

template class GrainVoice<1>;
template class GrainVoice<2>;
} // namespace kural::dsp
