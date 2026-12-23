#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "RandomLfo.h"
#include "Simd.h"

namespace ab::dsp
{

/** Granular "rotating tape head" pitch shifter designed to live inside the reverb loop.

    One input delay line is shared by two independent grain voices:
        voice A reads at  ratio = 2^( semitones / 12)
        voice B reads at  ratio = 2^(-semitones / 12)   (used by the Dual modes)

    Each voice overlaps up to four Hann-windowed grains. Grain length (base 60 ms) and spawn
    time are randomised by ±25 % and the read offset by up to 10 ms, which breaks the
    periodicity of a classic two-head shifter: instead of comb filtering it produces the noisy,
    ensemble-like sidebands that make the shimmer sound like a string section. No
    autocorrelation de-glitching is done on purpose.

    Reverse grains read their segment backwards in time before it is pitch shifted, which
    removes transients and gives an organ-like texture.

    A grain keeps the ratio and direction it was born with; pitch and direction changes thus
    take effect grain by grain and are inherently crossfaded by the windows (no clicks). */
class GrainPitchShifter
{
public:
    static constexpr int kMaxGrains = 4;
    static constexpr double kBaseGrainMs = 60.0;
    static constexpr double kGrainJitter = 0.25;
    static constexpr double kOffsetJitterMs = 10.0;
    static constexpr double kMinDelayMs = 1.0;
    static constexpr float kMaxRatio = 2.0f;

    void prepare (double sampleRate, std::uint32_t seed);
    void reset() noexcept;

    /** Sets the ratio used by grains spawned from now on. */
    void setSemitones (float semitones) noexcept;
    void setReverse (bool shouldReverse) noexcept { reverse = shouldReverse; }

    /** Writes one input sample and returns the output of the requested voices.
        Disabled voices are not computed (and are restarted cleanly when re-enabled). */
    void process (float input, bool enableA, bool enableB, float& outA, float& outB) noexcept
    {
        outA = enableA ? render (voices[0]) : (voices[0].enabled = false, 0.0f);
        outB = enableB ? render (voices[1]) : (voices[1].enabled = false, 0.0f);
        push (input);
    }

private:
    static constexpr std::size_t kLanes = static_cast<std::size_t> (kMaxGrains);
    static_assert (kLanes == 4);

    /** Up to four grains, rendered together. An idle lane is parked at phase 0, where the window
        is exactly zero, so it adds nothing and needs no branch. */
    struct Voice
    {
        alignas (16) std::array<double, kLanes> delay {};     // samples behind the write head
        alignas (16) std::array<double, kLanes> delayRate {}; // per sample: (1 - r) forward, (1 + r) reverse
        alignas (16) std::array<float, kLanes> phase {};      // window phase 0..1
        alignas (16) std::array<float, kLanes> phaseInc {};
        std::array<bool, kLanes> active {};
        double samplesToNext = 0.0;
        float ratio = 1.0f;
        bool enabled = false;

        void park (std::size_t lane) noexcept;
        void clear() noexcept;
    };

    /** Hann window with precomputed slopes; built once and read-only, shared by all shifters. */
    struct WindowTable
    {
        static constexpr std::size_t kSize = 1024;
        std::array<std::array<float, 2>, kSize + 1> nodes; // { value, slope to the next node }

        WindowTable() noexcept;
        static const WindowTable& get() noexcept;
    };

    float render (Voice& voice) noexcept
    {
        if (! voice.enabled)
        {
            voice.clear();
            voice.enabled = true;
        }

        voice.samplesToNext -= 1.0;
        if (voice.samplesToNext <= 0.0)
            spawn (voice);

        // Window
        const Float4 phase = Float4::load (voice.phase.data());
        const Float4 x = phase * Float4::all (static_cast<float> (WindowTable::kSize));
        alignas (16) std::int32_t index[4];
        const Float4 windowFraction = x - Float4::truncate (x, index);
        const auto node = [&] (std::size_t k) noexcept { return window->nodes[static_cast<std::size_t> (index[k])].data(); };
        Float4 value, slope;
        Float4::gatherPairs (node (0), node (1), node (2), node (3), value, slope);
        const Float4 gain = value + windowFraction * slope;

        // Read heads
        const Float4 d = Float4::clamp (Float4::fromDoubles (voice.delay.data()), Float4::all (kMinDelay), Float4::all (maxDelay));
        alignas (16) std::int32_t whole[4];
        const Float4 f = d - Float4::truncate (d, whole);
        const float* const base = line.data();
        const auto read = [&] (std::size_t k) noexcept
        { return Float4::loadUnaligned (base + ((writePos - static_cast<std::uint32_t> (whole[k]) - 2u) & mask)); };
        Float4 y2 = read (0), y1 = read (1), y0 = read (2), ym1 = read (3);
        Float4::transpose (y2, y1, y0, ym1);

        alignas (16) float out[4];
        (gain * lagrange4 (y2, y1, y0, ym1, f)).store (out);

        // Advance
        addInPlace4 (voice.delay.data(), voice.delayRate.data());
        const Float4 nextPhase = phase + Float4::load (voice.phaseInc.data());
        nextPhase.store (voice.phase.data());
        if (Float4::anyAtLeast (nextPhase, Float4::all (1.0f)))
            retireGrains (voice);

        return out[0] + out[1] + out[2] + out[3];
    }

    void push (float x) noexcept
    {
        const std::uint32_t pos = writePos & mask;
        line[pos] = x;
        if (pos < kGuard)
            line[mask + 1u + pos] = x;
        ++writePos;
    }

    void spawn (Voice& voice) noexcept;
    static void retireGrains (Voice& voice) noexcept;

    static constexpr float kMinDelay = 2.0f;   // Lagrange needs one newer sample
    static constexpr std::uint32_t kGuard = 3; // first samples repeated past the end of the line

    std::vector<float> line; // power-of-two circular buffer + guard
    std::uint32_t mask = 0;
    std::uint32_t writePos = 0;
    float maxDelay = 0.0f;
    const WindowTable* window = nullptr;

    std::array<Voice, 2> voices;
    FastRandom rng;
    std::uint32_t seed = 1;
    double sampleRate = 48000.0;
    double baseGrainSamples = 2880.0;
    double offsetJitterSamples = 480.0;
    double minDelaySamples = 52.0;
    float semitones = 0.0f;
    bool reverse = false;
};

} // namespace ab::dsp
