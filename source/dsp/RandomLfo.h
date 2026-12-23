#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "Simd.h"

namespace ab::dsp
{

/** Tiny deterministic PRNG (xorshift32). Each engine instance owns its generators and seeds
    them explicitly, so output is reproducible and there is no shared global state between
    plugin instances running on different host threads. */
class FastRandom
{
public:
    explicit FastRandom (std::uint32_t seed = 0x9E3779B9u) noexcept { setSeed (seed); }

    void setSeed (std::uint32_t seed) noexcept { state = seed != 0 ? seed : 0x6D2B79F5u; }

    std::uint32_t nextU32() noexcept
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }

    /** Uniform in [0, 1). */
    float nextFloat() noexcept { return static_cast<float> (nextU32() >> 8) * (1.0f / 16777216.0f); }

    /** Uniform in [-1, 1). */
    float nextBipolar() noexcept { return nextFloat() * 2.0f - 1.0f; }

private:
    std::uint32_t state = 1;
};

/** Bank of smoothed random LFOs: each one draws a new random breakpoint per period and
    interpolates with a Catmull-Rom (cubic Hermite) spline. Unlike sines they never repeat, so
    dozens of these with slightly different rates break up standing waves and metallic ringing in
    the diffuser network. The phase accumulators are double precision (tiny increments at
    0.01 Hz / 192 kHz). The spline coefficients only change once per period and are kept. */
template <std::size_t numLfos>
class RandomLfoBank
{
public:
    static_assert (numLfos % 4 == 0);

    void setSampleRate (double sampleRate) noexcept { invSampleRate = 1.0 / sampleRate; }

    /** Restarts one LFO. Call setRate() afterwards. */
    void restart (std::size_t i, std::uint32_t seed, float rateFactor) noexcept
    {
        factor[i] = rateFactor;
        rng[i].setSeed (seed);
        for (auto& p : points[i])
            p = rng[i].nextBipolar();
        phase[i] = static_cast<double> (rng[i].nextFloat()); // random start phase
        updateSpline (i);
    }

    void setRate (float rateHz) noexcept
    {
        for (std::size_t i = 0; i < numLfos; ++i)
            increment[i] = static_cast<double> (rateHz * factor[i]) * invSampleRate;
    }

    /** Advances LFOs first .. first + 3 (first is a multiple of four) by one sample. */
    Float4 next4 (std::size_t first) noexcept
    {
        addInPlace4 (&phase[first], &increment[first]);
        if (anyAtLeastOne4 (&phase[first]))
            nextPeriod (first);

        const Float4 t = Float4::fromDoubles (&phase[first]);
        return ((Float4::load (&a[first]) * t + Float4::load (&b[first])) * t + Float4::load (&c[first])) * t
             + Float4::load (&d[first]);
    }

private:
    void nextPeriod (std::size_t first) noexcept
    {
        for (std::size_t i = first; i < first + 4; ++i)
        {
            if (phase[i] < 1.0)
                continue;
            phase[i] -= 1.0;
            auto& p = points[i];
            p = { p[1], p[2], p[3], rng[i].nextBipolar() };
            updateSpline (i);
        }
    }

    void updateSpline (std::size_t i) noexcept
    {
        // Catmull-Rom between p[1] and p[2].
        const auto& p = points[i];
        a[i] = -0.5f * p[0] + 1.5f * p[1] - 1.5f * p[2] + 0.5f * p[3];
        b[i] = p[0] - 2.5f * p[1] + 2.0f * p[2] - 0.5f * p[3];
        c[i] = -0.5f * p[0] + 0.5f * p[2];
        d[i] = p[1];
    }

    alignas (16) std::array<double, numLfos> phase {}, increment {};
    alignas (16) std::array<float, numLfos> a {}, b {}, c {}, d {};
    std::array<std::array<float, 4>, numLfos> points {};
    std::array<FastRandom, numLfos> rng;
    std::array<float, numLfos> factor {};
    double invSampleRate = 1.0 / 48000.0;
};

} // namespace ab::dsp
