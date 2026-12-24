#pragma once
// Kural – the two vector kernels the analysis needs, SSE2 (every x64 CPU) with a plain fallback.
// Unaligned pointers and any length are fine. Results differ from a scalar loop only by float rounding.
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
 #include <emmintrin.h>
 #define KURAL_SSE2 1
#endif

namespace kural::dsp::simd
{
inline float dot (const float* a, const float* b, int n) noexcept
{
    int i = 0;
    float s = 0.0f;
#if KURAL_SSE2
    __m128 s0 = _mm_setzero_ps(), s1 = s0, s2 = s0, s3 = s0;
    for (; i + 16 <= n; i += 16)
    {
        s0 = _mm_add_ps (s0, _mm_mul_ps (_mm_loadu_ps (a + i),      _mm_loadu_ps (b + i)));
        s1 = _mm_add_ps (s1, _mm_mul_ps (_mm_loadu_ps (a + i + 4),  _mm_loadu_ps (b + i + 4)));
        s2 = _mm_add_ps (s2, _mm_mul_ps (_mm_loadu_ps (a + i + 8),  _mm_loadu_ps (b + i + 8)));
        s3 = _mm_add_ps (s3, _mm_mul_ps (_mm_loadu_ps (a + i + 12), _mm_loadu_ps (b + i + 12)));
    }
    for (; i + 4 <= n; i += 4) s0 = _mm_add_ps (s0, _mm_mul_ps (_mm_loadu_ps (a + i), _mm_loadu_ps (b + i)));
    s0 = _mm_add_ps (_mm_add_ps (s0, s1), _mm_add_ps (s2, s3));
    s0 = _mm_add_ps (s0, _mm_movehl_ps (s0, s0));
    s0 = _mm_add_ss (s0, _mm_shuffle_ps (s0, s0, 1));
    s = _mm_cvtss_f32 (s0);
#endif
    for (; i < n; ++i) s += a[i] * b[i];
    return s;
}

// y[i] = Σ_k c[k] · x[i + k], k < taps (x must hold n + taps − 1 samples)
inline void fir (const float* x, const float* c, int taps, float* y, int n) noexcept
{
    int i = 0;
#if KURAL_SSE2
    for (; i + 4 <= n; i += 4)
    {
        __m128 s = _mm_setzero_ps();
        for (int k = 0; k < taps; ++k) s = _mm_add_ps (s, _mm_mul_ps (_mm_set1_ps (c[k]), _mm_loadu_ps (x + i + k)));
        _mm_storeu_ps (y + i, s);
    }
#endif
    for (; i < n; ++i)
    {
        float s = 0.0f;
        for (int k = 0; k < taps; ++k) s += c[k] * x[i + k];
        y[i] = s;
    }
}
} // namespace kural::dsp::simd
