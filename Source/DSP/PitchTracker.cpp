#include "PitchTracker.h"
#include "Simd.h"
#include <algorithm>
#include <cmath>

namespace kural::dsp
{
namespace
{
constexpr float twoPi = 6.28318530718f;
float smooth (float a, float b, float x) noexcept           // smoothstep; a > b gives a falling step
{
    const float u = std::clamp ((x - a) / (b - a), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}
float level (double power) noexcept { return power > 1e-12 ? (float) (10.0 * std::log10 (power)) : -120.0f; }
}

InputProfile inputProfile (InputType t) noexcept
{
    switch (t)
    {
        case InputType::soprano:        return { 180.0f, 1400.0f, 0.30f };
        case InputType::altoTenor:      return { 95.0f, 700.0f, 0.25f };
        case InputType::lowMale:        return { 65.0f, 350.0f, 0.30f };
        case InputType::instrument:     return { 65.0f, 1500.0f, 0.10f };
        case InputType::bassInstrument: return { 32.0f, 250.0f, 0.35f };
        case InputType::automatic:
        case InputType::count:          break;
    }
    return { 65.0f, 1500.0f, 0.0f };
}

void PitchTracker::prepare (double hostSampleRate)
{
    fs = hostSampleRate > 1000.0 ? hostSampleRate : 48000.0;
    const int fA = std::max (1, (int) std::floor (fs / 21000.0));
    decA.prepare (fA);
    decB.prepare (2, 20, 0.42);
    fa = fs / fA;
    fb = 0.5 * fa;
    winA = (int) std::ceil (fa / 60.0) + 2;
    tauMinA = std::max (2, (int) std::floor (fa / 1500.0));
    tauHighA = (int) std::ceil (fa / 560.0) + 2;
    tauB = (int) std::ceil (fb / 60.0) + 2;
    winB = tauB;
    tauExt = (int) std::ceil (fb / 30.5) + 2;
    frameB = 2 * tauB + 1;
    hopA = std::max (1, (int) std::lround (0.005 * fa));
    hopSec = (float) (hopA / fa);
    ringA.assign (ringLen * 2, 0.0f);
    ringB.assign (ringLen * 2, 0.0f);
    dA.assign ((size_t) tauHighA + 2, 0.0f);
    qA = dA;
    dB.assign ((size_t) tauExt + 2, 0.0f);
    qB = dB;
    fft.prepare (fftLen);
    bins.assign ((size_t) fftLen, {});
    power.assign ((size_t) fftLen / 2, 0.0f);
    hann.resize ((size_t) frameB);
    for (int i = 0; i < frameB; ++i) hann[(size_t) i] = 0.5f - 0.5f * std::cos (twoPi * ((float) i + 0.5f) / (float) frameB);
    reset();
}

void PitchTracker::reset()
{
    decA.reset(); decB.reset();
    std::fill (ringA.begin(), ringA.end(), 0.0f);
    std::fill (ringB.begin(), ringB.end(), 0.0f);
    posA = posB = filled = sinceHop = 0;
    hostCount = 0;
    const auto p = inputProfile (type);
    loHz = p.lo; hiHz = p.hi; lambda = p.weight;
    nPrev = 0; prevU = 0.0f; lastTau = 0.0f;
    sinceVoiced = 1 << 20; voicedRun = 0; extHold = 0;
    rms10[0] = rms10[1] = rms10[2] = -120.0f;
    onsetHold = 0;
    rangeCentre = rangeTime = 0.0f;
    extCount = 0;
}

// d(τ) = Σ (x[j] − x[j+τ])² over `win` samples and its cumulative-mean normalisation; returns Σ x² of the window
double PitchTracker::difference (const float* x, int win, int tauMax, std::vector<float>& d, std::vector<float>& q) noexcept
{
    const double e0 = simd::dot (x, x, win);
    double eTau = e0, run = 0.0;
    d[0] = 0.0f; q[0] = 1.0f;
    for (int t = 1; t <= tauMax; ++t)
    {
        eTau += (double) x[t + win - 1] * x[t + win - 1] - (double) x[t - 1] * x[t - 1];
        const double v = std::max (0.0, e0 + eTau - 2.0 * (double) simd::dot (x, x + t, win));
        d[(size_t) t] = (float) v;
        run += v;
        q[(size_t) t] = run > 1e-12 ? (float) (v * t / run) : 1.0f;
    }
    return e0;
}

// The chosen lag at ~24 kHz, on the newest samples: the coarse lag comes from a longer, older window, so on
// a glide the minimum may lie several samples away. Walks down to it (at most 6 % off), then fits a parabola.
// centre = how far back (24 kHz samples) the middle of the compared stretch lies.
float PitchTracker::refine (float tauA, float& ap, float* centre) const noexcept
{
    const int c0 = std::max (2, (int) std::lround (tauA)), reach = std::max (2, (int) (0.06f * tauA));
    const int win = std::max (winA, std::min ((int) (1.2f * tauA), ringLen / 3));
    const int need = win + c0 + reach + 2;
    const float* x = ringA.data() + ((posA - need + ringLen) & (ringLen - 1));
    const double e0 = simd::dot (x, x, win);
    auto d = [&] (int t) { return std::max (0.0, e0 + simd::dot (x + t, x + t, win) - 2.0 * (double) simd::dot (x, x + t, win)); };
    int c = c0;
    double l = d (c - 1), m = d (c), r = d (c + 1);
    for (int guard = 0; guard < reach; ++guard)
    {
        if (l < m && l <= r && c - 2 >= 1) { --c; r = m; m = l; l = d (c - 1); }
        else if (r < m) { ++c; l = m; m = r; r = d (c + 1); }
        else break;
    }
    const double den = l - 2.0 * m + r;
    const double off = den > 1e-12 ? std::clamp (0.5 * (l - r) / den, -0.5, 0.5) : 0.0;
    ap = e0 > 1e-12 ? (float) (std::max (0.0, m - 0.25 * (l - r) * off) / (2.0 * e0)) : 1.0f;      // depth between samples
    const float tau = (float) std::max (2.0, c + off);
    if (centre != nullptr) *centre = (float) need - 0.5f * ((float) win + tau);
    return tau;
}

void PitchTracker::addHyp (Hyp* list, int& n, float tauA, float q) const noexcept
{
    for (int i = 0; i < n; ++i)
        if (std::abs (std::log2 (list[i].tauA / tauA)) < 25.0f / 1200.0f)
        {
            if (q < list[i].q) { list[i].tauA = tauA; list[i].q = q; }
            return;
        }
    if (n < maxHyp) { list[n++] = { tauA, q, 0.0f }; return; }
    int worst = 1;                                           // slot 0 is the first credible trough: never replaced
    for (int i = 2; i < n; ++i) if (list[i].q > list[worst].q) worst = i;
    if (q < list[worst].q) list[worst] = { tauA, q, 0.0f };
}

// power spectrum of the 12 kHz frame (Hann, zero-padded to 1024: 12 Hz steps), on first use in a hop
void PitchTracker::spectrum (const float* x, int n) noexcept
{
    for (int i = 0; i < n; ++i) bins[(size_t) i] = { x[i] * hann[(size_t) i], 0.0f };
    std::fill (bins.begin() + n, bins.end(), Fft::cpx { 0.0f, 0.0f });
    fft.forward (bins.data());
    for (int k = 0; k < fftLen / 2; ++k) power[(size_t) k] = std::norm (bins[(size_t) k]);
}

// how much of the spectrum the partials h·f explain (0 … 1), and whether only the even ones do
void PitchTracker::harmonicSupport (float f, float& support, float& evenOnly) const noexcept
{
    support = 0.5f; evenOnly = 0.0f;
    const float top = 0.45f * (float) fb, step = (float) fftLen / (float) fb;
    auto at = [&] (float hz) { return power[(size_t) std::clamp ((int) (hz * step + 0.5f), 0, fftLen / 2 - 1)]; };
    float sum = 0.0f, wsum = 0.0f;
    int even = 0, odd = 0, count = 0;
    for (int h = 1; h <= 8 && ((float) h + 0.5f) * f < top; ++h)
    {
        const float a = at ((float) h * f);
        float side[4] = { at (((float) h - 0.35f) * f), at (((float) h + 0.35f) * f), at (((float) h - 0.45f) * f), at (((float) h + 0.45f) * f) };
        std::sort (side, side + 4);
        const float noise = 0.5f * (side[1] + side[2]);
        const float b = std::clamp ((10.0f * std::log10 ((a + 1e-9f) / (noise + 1e-9f)) - 3.0f) / 15.0f, 0.0f, 1.0f);
        sum += b / (float) h; wsum += 1.0f / (float) h; ++count;
        if (h % 2 == 0) even += b > 0.6f; else odd += b > 0.3f;
    }
    if (count < 3) return;
    support = sum / wsum;
    evenOnly = even >= 2 && odd == 0 ? 1.0f : 0.0f;
}

TrackFrame PitchTracker::analyse() noexcept
{
    TrackFrame out;
    const int factor = decA.getFactor();
    const double delayA = decA.groupDelayInput(), delayB = delayA + decB.groupDelayInput() * factor;

    // ---- level: the analysed window, and 10 ms steps for onsets
    const float* b = ringB.data() + ((posB - frameB + ringLen) & (ringLen - 1));
    const double energy = simd::dot (b, b, frameB) / frameB;
    out.pitch.rmsDb = level (energy);
    {
        const int n10 = 2 * hopA;
        const float* a = ringA.data() + ((posA - n10 + ringLen) & (ringLen - 1));
        rms10[2] = rms10[1]; rms10[1] = rms10[0]; rms10[0] = level (simd::dot (a, a, n10) / n10);
    }
    if (rms10[0] > -55.0f && rms10[0] > rms10[2] + 6.0f) onsetHold = 6;    // the window needs ~30 ms to reach it

    // the input type's range glides to a new choice (no reset, no click)
    {
        const auto p = inputProfile (type);
        const float k = 1.0f - std::exp (-hopSec / 0.007f);
        loHz += (p.lo - loHz) * k; hiHz += (p.hi - hiHz) * k; lambda += (p.weight - lambda) * k;
    }

    auto finish = [&] (double back)
    {
        out.pitch.centreSample = hostCount - 1 - (std::int64_t) std::llround (back);
        return out;
    };
    ++sinceVoiced;
    if (sinceVoiced * hopSec > 0.3f) { rangeTime = 0.0f; }

    if (out.pitch.rmsDb < -65.0f)
    {
        nPrev = 0; prevU = 0.0f; voicedRun = 0; onsetHold = std::max (0, onsetHold - 1);
        if (sinceVoiced * hopSec > 0.2f) lastTau = 0.0f;
        out.pitch.voicing = Voicing::silence;
        return finish ((frameB - 0.5 * (winB + 0.5 * tauB)) * 2 * factor + delayB);
    }

    // ---- differences: short lags at ~24 kHz, the rest at ~12 kHz
    const int frameA = winA + tauHighA + 1;
    // both windows are centred on the same instant: the 12 kHz frame is longer, so the 24 kHz one starts later
    const int backA = std::min (ringLen - 1, 2 * frameB - (winB * 2 - winA));
    const float* a = ringA.data() + ((posA - std::max (frameA, backA) + ringLen) & (ringLen - 1));
    difference (a, winA, tauHighA, dA, qA);
    difference (b, winB, tauB, dB, qB);
    int maxB = tauB, winUsed = winB, frameUsed = frameB;

    Hyp hyp[maxHyp];
    int n = 0;
    const float qCred = 0.15f;
    const int splitB = (tauHighA - 3) / 2;
    auto collect = [&]
    {
        n = 0;
        // slot 0: the first credible trough (YIN's rule), else the deepest one
        float firstTau = 0.0f, firstQ = 1.0f, deepTau = 0.0f, deepQ = 2.0f;
        float tr[24], qr[24]; int nt = 0;
        auto trough = [&] (float tauA, float q)
        {
            if (firstTau == 0.0f && q < qCred) { firstTau = tauA; firstQ = q; }
            if (q < deepQ) { deepQ = q; deepTau = tauA; }
            if (nt < 24 && q < 0.6f) { tr[nt] = tauA; qr[nt++] = q; }
        };
        // (in the long analysis every lag comes from the long window: a short one sees a formant ringing
        // between two pulses of a low note as a pitch of its own)
        const bool longWindow = maxB > tauB;
        for (int t = tauMinA; t < tauHighA - 1 && ! longWindow; ++t)
            if (qA[(size_t) t] <= qA[(size_t) t - 1] && qA[(size_t) t] < qA[(size_t) t + 1]) trough ((float) t, qA[(size_t) t]);
        for (int t = longWindow ? tauMinA / 2 : splitB + 1; t < maxB; ++t)
            if (qB[(size_t) t] <= qB[(size_t) t - 1] && qB[(size_t) t] < qB[(size_t) t + 1])
            {
                // between two 12 kHz lags: take the parabola's depth so short periods are not penalised
                const float l = qB[(size_t) t - 1], m = qB[(size_t) t], r = qB[(size_t) t + 1], den = l - 2.0f * m + r;
                const float off = den > 1e-9f ? std::clamp (0.5f * (l - r) / den, -0.5f, 0.5f) : 0.0f;
                trough (2.0f * ((float) t + off), std::max (0.0f, m - 0.25f * (l - r) * off));
            }
        if (deepTau <= 0.0f) return;
        if (firstTau > 0.0f) addHyp (hyp, n, firstTau, firstQ); else addHyp (hyp, n, deepTau, deepQ);
        // then the alternatives that matter: fractions of the first (it may be a multiple of the real period),
        // its double (a strong even partial can fake half the period) and the previous pitch. Higher multiples
        // are never offered: they are always periodic too, and win by chance in noise.
        const float base = hyp[0].tauA;
        for (float want : { 0.5f * base, base / 3.0f, 0.25f * base, 0.2f * base, 2.0f * base, lastTau })
        {
            if (want < (float) tauMinA) continue;
            int bi = -1;
            for (int i = 0; i < nt; ++i)
                if (std::abs (tr[i] - want) < 0.05f * want + 1.0f && (bi < 0 || qr[i] < qr[bi])) bi = i;
            if (bi >= 0 && tr[bi] < 2.2f * base) addHyp (hyp, n, tr[bi], qr[bi]);
        }
    };
    collect();

    // ---- the long analysis for notes below ~62 Hz
    float bestQ = 1.0f;
    for (int i = 0; i < n; ++i) bestQ = std::min (bestQ, hyp[i].q);
    const bool bassType = type == InputType::bassInstrument;
    const bool allowRescue = type == InputType::automatic || type == InputType::instrument;
    const int frameExt = 2 * tauExt + 1;
    if (filled >= frameExt && out.pitch.rmsDb > -55.0f && (bassType || (allowRescue && (bestQ > 0.22f || extHold > 0))))
    {
        ++extCount;
        const float* x = ringB.data() + ((posB - frameExt + ringLen) & (ringLen - 1));
        difference (x, tauExt, tauExt, dB, qB);
        // outside the bass type a low note must be clearly periodic below the normal range, and stay so
        int low = tauB;
        for (int t = tauB; t < tauExt; ++t) if (qB[(size_t) t] < qB[(size_t) low]) low = t;
        const bool clear = qB[(size_t) low] < 0.08f;
        extHold = clear ? std::min (extHold + 2, 40) : std::max (0, extHold - 4);
        if (bassType || extHold >= 6)
        {
            maxB = tauExt; winUsed = tauExt; frameUsed = frameExt;
            collect();
            if (! bassType && n > 0 && hyp[0].tauA < 1.94f * (float) tauB && hyp[0].q > 0.12f) extHold = std::max (0, extHold - 4);
        }
        else
        {
            difference (b, winB, tauB, dB, qB);
            collect();
        }
    }
    else if (extHold > 0) extHold = 0;

    // ---- costs. Lags in raw normalised difference tell true multiples (equally good) from noise
    bestQ = 1.0f;
    for (int i = 0; i < n; ++i) bestQ = std::min (bestQ, hyp[i].q);
    // measured at ~24 kHz between samples: on whole lags a short period looks worse than its multiples
    auto raw = [&] (float tauA) { float ap = 1.0f; refine (tauA, ap); return ap; };
    float lo = loHz, hi = hiHz, lam = lambda;
    if (type == InputType::automatic && rangeTime > 0.3f && onsetHold == 0)
    {
        lo = std::exp2 (rangeCentre - 1.25f); hi = std::exp2 (rangeCentre + 1.25f); lam = std::max (lam, 0.10f);
    }
    // a second look at the spectrum only when an octave is genuinely open
    bool ambiguous = false;
    for (int i = 1; i < n && ! ambiguous; ++i)
    {
        const float r = std::abs (std::log2 (hyp[i].tauA / hyp[0].tauA));
        ambiguous = r > 0.9f && std::abs (hyp[i].q - hyp[0].q) < 0.35f && hyp[0].q > 0.02f;
    }
    if (ambiguous) spectrum (b, frameB);
    const float base = n > 0 ? hyp[0].tauA : 0.0f, rawBase = n > 0 ? raw (base) : 1.0f;
    for (int i = 0; i < n; ++i)
    {
        const float f = (float) fa / hyp[i].tauA;
        const float z = std::max ({ 0.0f, std::log2 (lo / f), std::log2 (f / hi) });
        float c = 3.0f * std::min (hyp[i].q, 1.0f) + lam * std::min (1.0f, z * z);
        if (i > 0)
        {
            const float ratio = hyp[i].tauA / base, rw = raw (hyp[i].tauA);
            if (ratio > 1.5f)                                 // a multiple of the first period
            {
                // any multiple of a period is periodic too: it must be clearly better, both in ratio and amount
                const bool better = rw < 0.25f * rawBase && rawBase - rw > 0.04f;
                c += better ? -0.10f : 0.70f;
            }
            else if (ratio < 0.7f)                            // a fraction: fine if just as periodic
                c += rw <= rawBase + 0.05f ? -0.30f : 0.10f;
            else c += 0.05f;
        }
        hyp[i].cost = c;
    }
    if (ambiguous)                                            // relative to the best supported one, so voicing is not affected
    {
        float sup[maxHyp], ev[maxHyp], top = 0.0f;
        for (int i = 0; i < n; ++i) { harmonicSupport ((float) fa / hyp[i].tauA, sup[i], ev[i]); top = std::max (top, sup[i]); }
        for (int i = 0; i < n; ++i) hyp[i].cost += 2.0f * (top - sup[i]) + 0.25f * ev[i];
    }
    // ---- the expected range decides open octaves, and only those. Out of range alone proves nothing (any
    // multiple of a period fits as well as the period), so the waveform has to lean towards the octave inside
    // the range; the range then lowers how far it must lean. A note outside the range with no such evidence
    // keeps its pitch, so a wrong Input Type does not move a clean voice.
    if (lam > 0.0f && n > 1)
    {
        auto outside = [&] (float tauA) { const float f = (float) fa / tauA; return std::max ({ 0.0f, std::log2 (lo / f), std::log2 (f / hi) }); };
        const float zBase = outside (base);
        for (int i = 1; i < n && zBase > 0.0f; ++i)
        {
            const float ratio = hyp[i].tauA / base, z = outside (hyp[i].tauA), rw = raw (hyp[i].tauA);
            const float pull = std::min (1.0f, 3.0f * (zBase - z)) * std::min (1.0f, lam / 0.25f);
            if (pull <= 0.0f) continue;
            const bool longer = std::abs (ratio - 2.0f) < 0.12f && rw < 0.6f * rawBase && rawBase - rw > 0.003f;    // even partials posing as the note
            const bool shorter = std::abs (ratio - 0.5f) < 0.03f && rw < 0.30f;                                    // a growl or fry an octave below
            if (longer) hyp[i].cost -= 1.4f * pull;
            else if (shorter) hyp[i].cost -= 1.4f * pull;
        }
    }
    const float unvoiced = 1.05f * std::clamp ((out.pitch.rmsDb + 65.0f) / 15.0f, 0.0f, 1.0f) * std::clamp ((0.30f - bestQ) / 0.25f, 0.0f, 1.0f)
                           + (out.pitch.rmsDb < -55.0f ? -1.0f : 0.0f);

    // an instrument's next note may be anything: a new attack drops the old pitch at once
    if (type == InputType::instrument && onsetHold == 6) { nPrev = 0; prevU = 0.0f; lastTau = 0.0f; }

    // ---- one causal decoding step
    const bool attack = onsetHold > 0;
    const float free = attack ? 0.15f : 1.0f;
    if (attack) --onsetHold;
    float cost[maxHyp], costU = unvoiced + prevU, minAll;
    for (int j = 0; j < nPrev; ++j) costU = std::min (costU, unvoiced + prevCost[j] + 0.12f);
    minAll = costU;
    int best = -1;
    for (int i = 0; i < n; ++i)
    {
        float in = prevU + 0.12f * free;
        for (int j = 0; j < nPrev; ++j)
        {
            const float cents = 1200.0f * std::abs (std::log2 (hyp[i].tauA / prev[j].tauA));
            in = std::min (in, prevCost[j] + free * std::min (0.8f, 0.10f * cents / (4000.0f * hopSec)));
        }
        cost[i] = hyp[i].cost + in;
        if (cost[i] < minAll) { minAll = cost[i]; best = i; }
    }
    prevU = std::min (costU - minAll, 2.0f);
    nPrev = n;
    float second = costU - minAll;
    for (int i = 0; i < n; ++i)
    {
        prev[i] = hyp[i];
        prevCost[i] = std::min (cost[i] - minAll, 2.0f);
        if (i != best) second = std::min (second, prevCost[i]);
    }
    out.octaveMargin = second;

    if (best < 0)
    {
        voicedRun = 0;
        if (sinceVoiced * hopSec > 0.2f) lastTau = 0.0f;
        out.aperiodicity = bestQ;
        out.pitch.voicing = out.pitch.rmsDb < -55.0f ? Voicing::silence : Voicing::unvoiced;
        return finish ((frameUsed - 0.5 * (winUsed + 0.5 * maxB)) * 2 * factor + delayB);
    }

    // ---- the chosen lag, refined; its time stamp
    float apRaw = 1.0f;
    float mid = 0.0f;
    const float tau = refine (hyp[best].tauA, apRaw, &mid);
    const double back = (double) mid * factor + delayA;
    out.pitch.f0Hz = (float) (fa / tau);
    out.aperiodicity = hyp[best].q;
    out.pitch.confidence = smooth (0.35f, 0.15f, hyp[best].q) * smooth (-60.0f, -45.0f, out.pitch.rmsDb);
    out.pitch.voicing = Voicing::voiced;
    out.onset = voicedRun == 0 && sinceVoiced * hopSec > 0.03f;
    if (attack && voicedRun > 0 && rms10[0] > rms10[2] + 6.0f) out.onset = true;
    ++voicedRun;
    sinceVoiced = 0;
    lastTau = tau;
    if (out.pitch.confidence > 0.9f && out.octaveMargin > 0.2f)
    {
        const float l = std::log2 (out.pitch.f0Hz);
        if (rangeTime <= 0.0f) rangeCentre = l;
        rangeTime = std::min (1.0f, rangeTime + hopSec);
        rangeCentre += std::clamp (l - rangeCentre, -0.02f, 0.02f) * hopSec / 0.02f;     // a running median, near enough
    }
    return finish (back);
}
} // namespace kural::dsp
