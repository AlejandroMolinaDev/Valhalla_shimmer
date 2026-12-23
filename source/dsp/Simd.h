#pragma once

#include <cstdint>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    #include <emmintrin.h>
    #define AB_SIMD_SSE2 1
#elif defined(__aarch64__) || defined(_M_ARM64)
    #include <arm_neon.h>
    #define AB_SIMD_NEON 1
#endif

namespace ab::dsp
{

/** Four floats processed at once: SSE2 (every x86-64 CPU) or NEON (every ARM64 CPU), with a
    scalar fallback. Only plain IEEE operations are exposed - no fused multiply-add, reciprocal
    estimates or horizontal sums - so each lane computes exactly what the scalar code would. */
struct Float4
{
#if AB_SIMD_SSE2
    __m128 v;

    static Float4 load (const float* p) noexcept { return { _mm_load_ps (p) }; }
    static Float4 loadUnaligned (const float* p) noexcept { return { _mm_loadu_ps (p) }; }
    static Float4 all (float x) noexcept { return { _mm_set1_ps (x) }; }
    static Float4 pair (float a, float b) noexcept { return { _mm_unpacklo_ps (_mm_set_ss (a), _mm_set_ss (b)) }; }
    void store (float* p) const noexcept { _mm_store_ps (p, v); }

    friend Float4 operator+ (Float4 a, Float4 b) noexcept { return { _mm_add_ps (a.v, b.v) }; }
    friend Float4 operator- (Float4 a, Float4 b) noexcept { return { _mm_sub_ps (a.v, b.v) }; }
    friend Float4 operator* (Float4 a, Float4 b) noexcept { return { _mm_mul_ps (a.v, b.v) }; }

    static Float4 clamp (Float4 x, Float4 lo, Float4 hi) noexcept { return { _mm_min_ps (_mm_max_ps (x.v, lo.v), hi.v) }; }

    /** Integer part as int32 (stored to p, 16-byte aligned); returns it converted back to float. */
    static Float4 truncate (Float4 x, std::int32_t* p) noexcept
    {
        const __m128i i = _mm_cvttps_epi32 (x.v);
        _mm_store_si128 (reinterpret_cast<__m128i*> (p), i);
        return { _mm_cvtepi32_ps (i) };
    }

    /** Four doubles (16-byte aligned) rounded to float. */
    static Float4 fromDoubles (const double* p) noexcept
    {
        return { _mm_movelh_ps (_mm_cvtpd_ps (_mm_load_pd (p)), _mm_cvtpd_ps (_mm_load_pd (p + 2))) };
    }

    static void transpose (Float4& a, Float4& b, Float4& c, Float4& d) noexcept { _MM_TRANSPOSE4_PS (a.v, b.v, c.v, d.v); }

    /** first = { a[0], b[0], c[0], d[0] }, second = { a[1], b[1], c[1], d[1] }. */
    static void gatherPairs (const float* a, const float* b, const float* c, const float* d, Float4& first, Float4& second) noexcept
    {
        const auto two = [] (const float* p) { return _mm_castpd_ps (_mm_load_sd (reinterpret_cast<const double*> (p))); };
        const __m128 ab = _mm_unpacklo_ps (two (a), two (b)); // a0 b0 a1 b1
        const __m128 cd = _mm_unpacklo_ps (two (c), two (d));
        first.v = _mm_movelh_ps (ab, cd);
        second.v = _mm_movehl_ps (cd, ab);
    }

    static bool anyAtLeast (Float4 a, Float4 b) noexcept { return _mm_movemask_ps (_mm_cmpge_ps (a.v, b.v)) != 0; }

    float first() const noexcept { return _mm_cvtss_f32 (v); }
    float second() const noexcept { return _mm_cvtss_f32 (_mm_shuffle_ps (v, v, 1)); }
#elif AB_SIMD_NEON
    float32x4_t v;

    static Float4 load (const float* p) noexcept { return { vld1q_f32 (p) }; }
    static Float4 loadUnaligned (const float* p) noexcept { return { vld1q_f32 (p) }; }
    static Float4 all (float x) noexcept { return { vdupq_n_f32 (x) }; }
    static Float4 pair (float a, float b) noexcept { return { vsetq_lane_f32 (b, vsetq_lane_f32 (a, vdupq_n_f32 (0.0f), 0), 1) }; }
    void store (float* p) const noexcept { vst1q_f32 (p, v); }

    friend Float4 operator+ (Float4 a, Float4 b) noexcept { return { vaddq_f32 (a.v, b.v) }; }
    friend Float4 operator- (Float4 a, Float4 b) noexcept { return { vsubq_f32 (a.v, b.v) }; }
    friend Float4 operator* (Float4 a, Float4 b) noexcept { return { vmulq_f32 (a.v, b.v) }; }

    static Float4 clamp (Float4 x, Float4 lo, Float4 hi) noexcept { return { vminq_f32 (vmaxq_f32 (x.v, lo.v), hi.v) }; }

    static Float4 truncate (Float4 x, std::int32_t* p) noexcept
    {
        const int32x4_t i = vcvtq_s32_f32 (x.v);
        vst1q_s32 (p, i);
        return { vcvtq_f32_s32 (i) };
    }

    static Float4 fromDoubles (const double* p) noexcept
    {
        return { vcombine_f32 (vcvt_f32_f64 (vld1q_f64 (p)), vcvt_f32_f64 (vld1q_f64 (p + 2))) };
    }

    static void transpose (Float4& a, Float4& b, Float4& c, Float4& d) noexcept
    {
        const float32x4x2_t ab = vtrnq_f32 (a.v, b.v);
        const float32x4x2_t cd = vtrnq_f32 (c.v, d.v);
        a.v = vcombine_f32 (vget_low_f32 (ab.val[0]), vget_low_f32 (cd.val[0]));
        b.v = vcombine_f32 (vget_low_f32 (ab.val[1]), vget_low_f32 (cd.val[1]));
        c.v = vcombine_f32 (vget_high_f32 (ab.val[0]), vget_high_f32 (cd.val[0]));
        d.v = vcombine_f32 (vget_high_f32 (ab.val[1]), vget_high_f32 (cd.val[1]));
    }

    static void gatherPairs (const float* a, const float* b, const float* c, const float* d, Float4& first, Float4& second) noexcept
    {
        const float32x4x2_t r = vuzpq_f32 (vcombine_f32 (vld1_f32 (a), vld1_f32 (b)), vcombine_f32 (vld1_f32 (c), vld1_f32 (d)));
        first.v = r.val[0];
        second.v = r.val[1];
    }

    static bool anyAtLeast (Float4 a, Float4 b) noexcept { return vmaxvq_u32 (vcgeq_f32 (a.v, b.v)) != 0; }

    float first() const noexcept { return vgetq_lane_f32 (v, 0); }
    float second() const noexcept { return vgetq_lane_f32 (v, 1); }
#else
    float v[4];

    static Float4 load (const float* p) noexcept { return { { p[0], p[1], p[2], p[3] } }; }
    static Float4 loadUnaligned (const float* p) noexcept { return load (p); }
    static Float4 all (float x) noexcept { return { { x, x, x, x } }; }
    static Float4 pair (float a, float b) noexcept { return { { a, b, 0.0f, 0.0f } }; }
    void store (float* p) const noexcept { for (int i = 0; i < 4; ++i) p[i] = v[i]; }

    friend Float4 operator+ (Float4 a, Float4 b) noexcept { for (int i = 0; i < 4; ++i) a.v[i] += b.v[i]; return a; }
    friend Float4 operator- (Float4 a, Float4 b) noexcept { for (int i = 0; i < 4; ++i) a.v[i] -= b.v[i]; return a; }
    friend Float4 operator* (Float4 a, Float4 b) noexcept { for (int i = 0; i < 4; ++i) a.v[i] *= b.v[i]; return a; }

    static Float4 clamp (Float4 x, Float4 lo, Float4 hi) noexcept
    {
        for (int i = 0; i < 4; ++i)
        {
            const float raised = x.v[i] > lo.v[i] ? x.v[i] : lo.v[i]; // NaN becomes lo, as in SSE
            x.v[i] = raised < hi.v[i] ? raised : hi.v[i];
        }
        return x;
    }

    static Float4 truncate (Float4 x, std::int32_t* p) noexcept
    {
        for (int i = 0; i < 4; ++i)
        {
            p[i] = static_cast<std::int32_t> (x.v[i]);
            x.v[i] = static_cast<float> (p[i]);
        }
        return x;
    }

    static Float4 fromDoubles (const double* p) noexcept
    {
        return { { static_cast<float> (p[0]), static_cast<float> (p[1]), static_cast<float> (p[2]), static_cast<float> (p[3]) } };
    }

    static void transpose (Float4& a, Float4& b, Float4& c, Float4& d) noexcept
    {
        const Float4 r[4] = { a, b, c, d };
        for (int i = 0; i < 4; ++i)
        {
            a.v[i] = r[i].v[0];
            b.v[i] = r[i].v[1];
            c.v[i] = r[i].v[2];
            d.v[i] = r[i].v[3];
        }
    }

    static void gatherPairs (const float* a, const float* b, const float* c, const float* d, Float4& first, Float4& second) noexcept
    {
        first = { { a[0], b[0], c[0], d[0] } };
        second = { { a[1], b[1], c[1], d[1] } };
    }

    static bool anyAtLeast (Float4 a, Float4 b) noexcept
    {
        return a.v[0] >= b.v[0] || a.v[1] >= b.v[1] || a.v[2] >= b.v[2] || a.v[3] >= b.v[3];
    }

    float first() const noexcept { return v[0]; }
    float second() const noexcept { return v[1]; }
#endif
};

/** Adds four doubles to four doubles in place (both 16-byte aligned). */
inline void addInPlace4 (double* a, const double* b) noexcept
{
#if AB_SIMD_SSE2
    _mm_store_pd (a, _mm_add_pd (_mm_load_pd (a), _mm_load_pd (b)));
    _mm_store_pd (a + 2, _mm_add_pd (_mm_load_pd (a + 2), _mm_load_pd (b + 2)));
#elif AB_SIMD_NEON
    vst1q_f64 (a, vaddq_f64 (vld1q_f64 (a), vld1q_f64 (b)));
    vst1q_f64 (a + 2, vaddq_f64 (vld1q_f64 (a + 2), vld1q_f64 (b + 2)));
#else
    for (int i = 0; i < 4; ++i)
        a[i] += b[i];
#endif
}

/** True when any of four doubles is >= 1. */
inline bool anyAtLeastOne4 (const double* a) noexcept
{
#if AB_SIMD_SSE2
    const __m128d one = _mm_set1_pd (1.0);
    return (_mm_movemask_pd (_mm_cmpge_pd (_mm_load_pd (a), one)) | _mm_movemask_pd (_mm_cmpge_pd (_mm_load_pd (a + 2), one))) != 0;
#else
    return a[0] >= 1.0 || a[1] >= 1.0 || a[2] >= 1.0 || a[3] >= 1.0;
#endif
}

/** 3rd-order Lagrange interpolation at four independent positions. y2 .. ym1 are the samples at
    delays i+2 .. i-1 and f the fraction past delay i (nodes at -1, 0, 1, 2).

    Lagrange (rather than linear) interpolation is used because the delay lines sit inside long
    feedback loops: linear interpolation acts as a modulated low-pass filter that would darken
    and dull the tail on every recirculation. */
inline Float4 lagrange4 (Float4 y2, Float4 y1, Float4 y0, Float4 ym1, Float4 f) noexcept
{
    const Float4 sixth = Float4::all (1.0f / 6.0f);
    const Float4 half = Float4::all (0.5f);
    const Float4 zero = Float4::all (0.0f);
    const Float4 fp1 = f + Float4::all (1.0f);
    const Float4 fm1 = f - Float4::all (1.0f);
    const Float4 fm2 = f - Float4::all (2.0f);

    const Float4 cm1 = (zero - f) * fm1 * fm2 * sixth;
    const Float4 c0 = fp1 * fm1 * fm2 * half;
    const Float4 c1 = (zero - fp1) * f * fm2 * half;
    const Float4 c2 = fp1 * f * fm1 * sixth;

    return cm1 * ym1 + c0 * y0 + c1 * y1 + c2 * y2;
}

} // namespace ab::dsp
