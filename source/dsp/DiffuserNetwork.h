#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "RandomLfo.h"
#include "ReverbModes.h"
#include "Simd.h"

namespace ab::dsp
{

/** Two parallel cascades (L and R) of modulated Schroeder allpass diffusers, each in its
    single-delay-line form:

        v[n] = x[n] + g * v[n - D]
        y[n] = -g * v[n] + v[n - D]

    which has H(z) = (z^-D - g) / (1 - g z^-D), i.e. |H| = 1 for |g| < 1. With g = 0 a stage is a
    pure delay of D samples, which turns the network into a plain (ping-pong) delay line.

    - Diffusion sets the allpass coefficient g (clamped to 0.98 for numerical safety).
    - Size scales every stage length; changing it in real time glides the delay lengths and
      therefore produces the characteristic pitch sweep (smoothed, so no clicks).
    - Each stage has its own random LFO whose rate is spread around Mod Rate; depth is a
      constant number of samples, so its audible detune grows with Diffusion.

    The delayed samples v[n - D] do not depend on the current input (D >= 2), so the LFOs, delay
    times and interpolation of every stage are computed four lanes at a time; only the short
    allpass recursion runs stage after stage. Lanes are ordered L0 R0 L1 R1 ...

    All memory is allocated in prepare(); process() is allocation- and lock-free. */
class DiffuserNetwork
{
public:
    static constexpr float kMaxDiffusion = 0.98f;
    static constexpr float kMaxModDepthSamples48k = 64.0f;

    /** Allocates every stage for its longest mode at Size = 100 % plus modulation headroom. */
    void prepare (double sampleRate);

    /** Switches to a mode, clears its delay lines and restarts the LFOs (at 1 Hz until the next
        setModulationRate()). Real-time safe. */
    void setMode (ReverbMode mode) noexcept;

    /** rateHz: average LFO rate of every stage. */
    void setModulationRate (float rateHz) noexcept;

    /** Processes one stereo sample. sizeFactor in (0, 1], g in [0, kMaxDiffusion], modDepth = peak
        modulation in samples at the current sample rate (smoothed by the caller: a jump in depth
        is a jump in delay time, i.e. a click). */
    void process (float inL, float inR, float& outL, float& outR, float sizeFactor, float g, float modDepth) noexcept
    {
        alignas (16) std::array<float, kMaxLanes> delayed;  // v[n - D]
        alignas (16) std::array<float, kMaxLanes> scaled;   // g * v[n - D]

        const float* const base = storage.data();
        const Float4 size4 = Float4::all (sizeFactor);
        const Float4 depth4 = Float4::all (modDepth);
        const Float4 g4 = Float4::all (g);
        const Float4 minDelay4 = Float4::all (kMinDelay);
        const Float4 maxDelay4 = Float4::all (maxDelay);

        for (std::size_t lane = 0; lane < numLanes; lane += 4)
        {
            const Float4 wanted = Float4::load (&baseLength[lane]) * size4 + depth4 * lfos.next4 (lane);
            const Float4 d = Float4::clamp (wanted, minDelay4, maxDelay4);
            alignas (16) std::int32_t whole[4];
            const Float4 f = d - Float4::truncate (d, whole);

            // Four consecutive samples per lane, oldest first: delays i+2, i+1, i, i-1.
            const auto read = [&] (std::size_t k) noexcept
            {
                const auto pos = (writePos - static_cast<std::uint32_t> (whole[k]) - 2u) & mask[lane + k];
                return Float4::loadUnaligned (base + offset[lane + k] + pos);
            };
            Float4 y2 = read (0), y1 = read (1), y0 = read (2), ym1 = read (3);
            Float4::transpose (y2, y1, y0, ym1);

            const Float4 v = lagrange4 (y2, y1, y0, ym1, f);
            v.store (&delayed[lane]);
            (g4 * v).store (&scaled[lane]);
        }

        float* const write = storage.data();
        float l = inL, r = inR;
        for (std::size_t lane = 0; lane < numStageLanes; lane += 2)
        {
            const float vL = l + scaled[lane];
            const float vR = r + scaled[lane + 1];
            write[offset[lane] + (writePos & mask[lane])] = vL;
            write[offset[lane + 1] + (writePos & mask[lane + 1])] = vR;
            l = delayed[lane] - g * vL;
            r = delayed[lane + 1] - g * vR;
        }
        outL = l;
        outR = r;

        if ((writePos & (kMinLineLength - 1u)) < kGuard)
            mirrorGuard();
        ++writePos;
    }

private:
    static constexpr std::size_t kMaxLanes = 2 * kMaxStages; // a multiple of four
    static constexpr float kMinDelay = 2.0f;                 // Lagrange needs one newer sample
    static constexpr std::uint32_t kMinLineLength = 16;
    static constexpr std::uint32_t kGuard = 3; // first samples repeated past the end of each line

    void mirrorGuard() noexcept;
    std::uint32_t lineLength (float baseLength48k) const noexcept;

    // Hot per-lane state, read on every sample.
    alignas (16) std::array<float, kMaxLanes> baseLength {}; // samples at Size = 100 %
    std::array<std::uint32_t, kMaxLanes> offset {};          // start of each line in storage
    std::array<std::uint32_t, kMaxLanes> mask {};
    std::uint32_t writePos = 0;                              // shared by every line
    float maxDelay = 0.0f;
    std::size_t numLanes = 0;      // rounded up to a multiple of four
    std::size_t numStageLanes = 0; // lanes that belong to a stage
    RandomLfoBank<kMaxLanes> lfos;

    std::vector<float> storage; // every delay line, back to back
    double sampleRate = 48000.0;
};

} // namespace ab::dsp
