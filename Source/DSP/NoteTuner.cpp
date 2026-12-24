#include "NoteTuner.h"
#include <algorithm>
#include <cmath>

namespace kural::dsp
{
namespace
{
float smooth (float a, float b, float x) noexcept
{
    const float u = std::clamp ((x - a) / (b - a), 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}
}

void NoteTuner::reset() noexcept
{
    phraseBreak();
    pos = 0; degree = 0; note = trend = age = noteCentre = 0.0f;
    fitB0 = fitB1 = fitA = fitB = fitF = fitAge = 0.0f; sinceFit = 0;
    vib[0] = vib[1] = vib[2] = 0.0f;
    tr = Trace {};
}

// weighted least squares over the contiguous history for 3 … 8.5 Hz; kept only when a sine explains the motion.
// A best fit at either end of the range means the motion is slower or faster than that: not used.
void NoteTuner::fitVibrato() noexcept
{
    const int n = std::min (count, histLen);
    if (n < 32) { fitOk = 0; return; }
    double w0 = 0, wt = 0, wtt = 0, wx = 0, wtx = 0, wxx = 0;
    float t[histLen], x[histLen], w[histLen];
    const float ref = at (0);
    int good = 0;
    for (int i = 0; i < n; ++i)
    {
        const int k = (pos - 1 - i + 2 * histLen) % histLen;
        t[i] = -0.005f * (float) i; x[i] = hist[k] - ref; w[i] = weight[k];
        good += w[i] > 0.25f;
        w0 += w[i]; wt += w[i] * t[i]; wtt += w[i] * t[i] * t[i];
        wx += w[i] * x[i]; wtx += w[i] * t[i] * x[i]; wxx += w[i] * x[i] * x[i];
    }
    const double det = w0 * wtt - wt * wt;
    if (good < (7 * n) / 10 || det < 1e-9) { fitOk = 0; return; }
    const double l1 = (w0 * wtx - wt * wx) / det, l0 = (wx - l1 * wt) / w0;
    const double lineErr = std::max (1e-9, wxx - l0 * wx - l1 * wtx);
    double bestErr = lineErr, best[4] {}, bestF = 0.0;
    constexpr int grid = 14;
    int bestQ = -1;
    for (int q = 0; q < grid; ++q)
    {
        const float f = 2.5f + 0.5f * (float) q;
        if ((float) n * 0.005f * f < 1.0f) continue;
        double M[4][5] {};
        const float a = 6.2831853f * f * -0.005f, cr = std::cos (a), ci = std::sin (a);
        float s = 0.0f, c = 1.0f;
        for (int i = 0; i < n; ++i)
        {
            const double ws = w[i] * s, wc = w[i] * c;
            M[0][2] += ws; M[0][3] += wc; M[1][2] += ws * t[i]; M[1][3] += wc * t[i];
            M[2][2] += ws * s; M[2][3] += ws * c; M[3][3] += wc * c;
            M[2][4] += ws * x[i]; M[3][4] += wc * x[i];
            const float c2 = c * cr - s * ci; s = s * cr + c * ci; c = c2;
        }
        M[0][0] = w0; M[0][1] = M[1][0] = wt; M[1][1] = wtt; M[0][4] = wx; M[1][4] = wtx;
        M[2][0] = M[0][2]; M[3][0] = M[0][3]; M[2][1] = M[1][2]; M[3][1] = M[1][3]; M[3][2] = M[2][3];
        const double rhs[4] = { M[0][4], M[1][4], M[2][4], M[3][4] };
        bool ok = true;
        for (int i = 0; i < 4 && ok; ++i)                     // elimination with partial pivoting
        {
            int p = i;
            for (int r = i + 1; r < 4; ++r) if (std::abs (M[r][i]) > std::abs (M[p][i])) p = r;
            if (std::abs (M[p][i]) < 1e-7) { ok = false; break; }
            if (p != i) for (int k = i; k < 5; ++k) std::swap (M[p][k], M[i][k]);
            for (int r = i + 1; r < 4; ++r)
            {
                const double g = M[r][i] / M[i][i];
                for (int k = i; k < 5; ++k) M[r][k] -= g * M[i][k];
            }
        }
        if (! ok) continue;
        double z[4];
        for (int i = 3; i >= 0; --i)
        {
            double v = M[i][4];
            for (int k = i + 1; k < 4; ++k) v -= M[i][k] * z[k];
            z[i] = v / M[i][i];
        }
        const double err = wxx - z[0] * rhs[0] - z[1] * rhs[1] - z[2] * rhs[2] - z[3] * rhs[3];
        if (err < bestErr) { bestErr = err; bestF = f; bestQ = q; for (int i = 0; i < 4; ++i) best[i] = z[i]; }
    }
    const double amp = std::sqrt (best[2] * best[2] + best[3] * best[3]);
    if (bestQ > 0 && bestQ < grid - 1 && (double) n * 0.005 * bestF >= 1.25 && bestErr < 0.4 * lineErr && amp > 8.0 && amp < 250.0 && std::abs (best[1]) < 1500.0)
    {
        fitOk = std::abs ((float) bestF - fitF) <= 0.51f ? std::min (fitOk + 1, 8) : 1;
        fitB0 = (float) best[0] + ref; fitB1 = (float) best[1]; fitA = (float) best[2]; fitB = (float) best[3];
        fitF = (float) bestF; fitAge = 0.0f;
    }
    else fitOk = 0;
}

float NoteTuner::update (const Input& in) noexcept
{
    if (! params.on) { correction = 0.0f; haveNote = false; return 0.0f; }
    const float dt = std::clamp (in.dt, 1.0e-4f, 0.1f), C = std::clamp (in.confidence, 0.0f, 1.0f);
    const bool sure = C >= 0.85f;
    const float X = 100.0f * in.midi;
    if (! std::isfinite (X)) { reset(); return 0.0f; }
    const float kept = std::clamp (params.vibrato, 0.0f, 1.0f);

    // ---- a leap (≥ 80 cents from the recent median) is a new note, not a trend; unsure ones need a second frame
    bool attack = in.onset || ! haveNote || count == 0;
    if (! attack)
    {
        float m[5]; const int k = std::min (count, 5);
        for (int i = 0; i < k; ++i) m[i] = at (i);
        std::nth_element (m, m + k / 2, m + k);
        if (std::abs (X - m[k / 2]) >= 80.0f && std::abs (X - at (0)) > 25.0f)
        {
            if (sure || pendingJump > 0) attack = true;
            else { pendingJump = 1; return correctionSemis(); }
        }
    }
    pendingJump = 0;
    if (attack) { count = 0; fitOk = 0; fitStrength = 0.0f; vib[0] = vib[1] = vib[2] = 0.0f; }
    hist[pos] = X; weight[pos] = C * C;
    pos = (pos + 1) % histLen; count = std::min (count + 1, histLen);
    trend = count >= 3 ? (at (0) + at (1) + at (2)) / 3.0f : count == 2 ? 0.5f * (at (0) + at (1)) : X;

    // ---- vibrato: refitted every 20 ms, advanced in between; only needed when some of it is kept
    float osc = 0.0f, line = trend;
    if (kept > 0.0f)
    {
        fitAge += dt;
        if (++sinceFit >= 4) { sinceFit = 0; fitVibrato(); }
        const float want = fitOk >= 2 ? 1.0f : 0.0f;
        fitStrength += (want - fitStrength) * (1.0f - std::exp (-dt / 0.03f));
        const float ph = 6.2831853f * fitF * fitAge;
        osc = fitA * std::sin (ph) + fitB * std::cos (ph);
        line = fitB0 + fitB1 * fitAge;
    }
    else { fitStrength = 0.0f; fitOk = 0; }
    vib[2] = vib[1]; vib[1] = vib[0]; vib[0] = osc * fitStrength;
    const float vibMean = count >= 3 ? (vib[0] + vib[1] + vib[2]) / 3.0f : vib[0];
    const float decision = trend - kept * vibMean;

    // ---- the note
    float band = sure ? 1.0f : 3.0f;
    band += (10.0f - band) * kept;                            // natural: steady singing may lean on a note's edge
    const auto& sc = params.scale;
    const int cand = sc.nearestDegree (0.01f * decision);
    const float candC = 100.0f * (float) sc.noteOfDegree (cand);
    tr.before = note; tr.changed = false;
    auto accept = [&]
    {
        tr.changed = haveNote && cand != degree;
        degree = cand; note = candC; age = 0.0f; noteCentre = trend - kept * vibMean; centreAge = 0.0f; haveNote = true; havePending = false;
    };
    if (attack) accept();
    else if (cand != degree && std::abs (decision - note) - std::abs (decision - candC) > 2.0f * band)
    {
        if (sure || (havePending && pending == cand)) accept();
        else { havePending = true; pending = cand; }
    }
    else havePending = false;
    age += dt;

    // ---- the singer's motion around the note: fitted vibrato when there is one, else the distance from the
    // note's running centre (which also keeps scoops and drift)
    if (age < 0.08f && count >= 3 && std::abs (at (0) - at (2)) > 15.0f) { noteCentre = X; centreAge = 0.0f; }   // still arriving
    centreAge += dt;
    noteCentre += (X - noteCentre) * std::max (dt / centreAge, dt / 0.4f);
    const float centre = noteCentre + (line - noteCentre) * fitStrength * smooth (0.25f, 0.5f, age);
    const float V = X - centre;

    // ---- flex: how much of the correction this distance from the note gets
    float capture = 1.0f;
    const float F = std::clamp (params.flex, 0.0f, 1.0f);
    if (F > 0.0f)
    {
        const float d = centre * kept + (trend) * (1.0f - kept) - note;
        const int next = sc.noteOfDegree (degree + (d >= 0.0f ? 1 : -1));
        const float half = std::max (1.0f, 50.0f * std::abs ((float) next - 0.01f * note));
        const float b = 1.0f - 0.90f * F;
        capture = 1.0f - F * smooth (0.5f * b, b, std::abs (d) / half);
    }
    const float trust = smooth (0.0f, 0.35f, C);
    const float desired = std::clamp (params.amount, 0.0f, 1.0f) * trust * capture * (note - X + kept * V);

    // ---- motion
    const float tau0 = 0.001f * std::clamp (params.retuneMs, 0.0f, 400.0f);
    const float tau = tau0 * (1.0f + 4.0f * std::clamp (params.humanize, 0.0f, 1.0f) * smooth (0.20f, 0.50f, age));
    correction += (desired - correction) * (tau <= 1.0e-4f ? 1.0f : -std::expm1 (-dt / tau));
    if (! std::isfinite (correction)) reset();

    tr.raw = X; tr.trend = trend; tr.target = note; tr.vibrato = V; tr.capture = capture; tr.desired = desired;
    tr.applied = correction; tr.age = age; tr.band = band; tr.vibratoFit = fitStrength > 0.5f;
    return correctionSemis();
}
} // namespace kural::dsp
