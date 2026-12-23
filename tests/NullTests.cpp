// Null tests: the current engine must reproduce the frozen reference engine (tests/reference),
// plus the real-time safety check (no heap traffic in the audio callbacks).

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "AllocationCounter.h"
#include "EngineConversion.h"

#if defined(__x86_64__) || defined(_M_X64)
    #define AB_NULL_BIT_EXACT 1
#endif

namespace
{

using ab::dsp::ColorMode;
using ab::dsp::EngineParameters;
using ab::dsp::PitchMode;
using ab::dsp::ReverbMode;

[[maybe_unused]] constexpr double kAllowedResidual = 3.1622776601683795e-5; // -90 dBFS (non-x86 only)

/** Own PRNG so that the test signals do not depend on the code under test. */
struct Random
{
    std::uint32_t state;
    explicit Random (std::uint32_t seed) : state (seed * 2654435761u + 1u) {}
    std::uint32_t next()
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    float unit() { return static_cast<float> (next() >> 8) * (1.0f / 16777216.0f); }
    float range (float lo, float hi) { return lo + (hi - lo) * unit(); }
    int below (int n) { return static_cast<int> (next() % static_cast<std::uint32_t> (n)); }
};

struct Stereo
{
    std::vector<float> l, r;
    explicit Stereo (std::size_t n) : l (n, 0.0f), r (n, 0.0f) {}
    std::size_t size() const { return l.size(); }
};

/** Noise burst, sine burst, a second noise burst, then silence (the tail). */
Stereo testSignal (double sampleRate, double seconds, float amplitude, std::uint32_t seed)
{
    Stereo s (static_cast<std::size_t> (sampleRate * seconds));
    Random rng (seed);
    const auto at = [&] (double t) { return std::min (s.size(), static_cast<std::size_t> (sampleRate * t)); };

    for (std::size_t i = 0; i < at (0.25); ++i)
    {
        s.l[i] = amplitude * rng.range (-1.0f, 1.0f);
        s.r[i] = amplitude * rng.range (-1.0f, 1.0f);
    }
    for (auto i = at (0.35); i < at (0.6); ++i)
    {
        const double t = static_cast<double> (i) / sampleRate;
        s.l[i] = amplitude * static_cast<float> (std::sin (6.283185307179586 * 220.0 * t));
        s.r[i] = amplitude * static_cast<float> (std::sin (6.283185307179586 * 331.0 * t));
    }
    for (auto i = at (0.8); i < at (0.85); ++i)
    {
        s.l[i] = amplitude * rng.range (-1.0f, 1.0f);
        s.r[i] = amplitude * rng.range (-1.0f, 1.0f);
    }
    return s;
}

std::uint32_t bits (float x)
{
    std::uint32_t u = 0;
    std::memcpy (&u, &x, sizeof (u));
    return u == 0x80000000u ? 0u : u; // +0 == -0
}

/** Drives both engines in lock-step and records any difference. */
class Pair
{
public:
    void prepare (double sampleRate)
    {
        current.prepare (sampleRate);
        reference.prepare (sampleRate);
    }

    void reset()
    {
        current.reset();
        reference.reset();
    }

    void set (const EngineParameters& p)
    {
        current.setParameters (p);
        reference.setParameters (ab::test::toReference (p));
    }

    void setBypassed (bool b)
    {
        current.setBypassed (b);
        reference.setBypassed (b);
    }

    /** Processes in[pos, pos + n) as one host block through both engines and compares. */
    void block (const Stereo& in, std::size_t pos, std::size_t n)
    {
        const auto first = static_cast<std::ptrdiff_t> (pos);
        const auto last = static_cast<std::ptrdiff_t> (pos + n);
        curL.assign (in.l.begin() + first, in.l.begin() + last);
        curR.assign (in.r.begin() + first, in.r.begin() + last);
        refL = curL;
        refR = curR;

        const auto count = static_cast<int> (n);
        current.process (curL.data(), curR.data(), count);
        reference.process (refL.data(), refR.data(), count);

        for (std::size_t i = 0; i < n; ++i)
        {
            checkOutput ("left", samples + i, curL[i], refL[i], in.l[pos + i]);
            checkOutput ("right", samples + i, curR[i], refR[i], in.r[pos + i]);
        }
        checkMeter ("wet RMS L (block start)", samples, current.getLastWetRms (0), reference.getLastWetRms (0));
        checkMeter ("wet RMS R (block start)", samples, current.getLastWetRms (1), reference.getLastWetRms (1));
        checkMeter ("input RMS (block start)", samples, current.getLastInputRms(), reference.getLastInputRms());
        if (current.getNumResets() != reference.getNumResets())
            note ("safety reset count (block start)", samples, current.getNumResets(), reference.getNumResets());
        samples += n;
    }

    /** Whole signal in blocks of the given sizes (cycled), parameters re-sent per block. */
    void run (const EngineParameters& p, const Stereo& in, const std::vector<int>& blocks = { 512 })
    {
        std::size_t pos = 0, k = 0;
        while (pos < in.size())
        {
            const auto n = std::min (static_cast<std::size_t> (blocks[k++ % blocks.size()]), in.size() - pos);
            set (p);
            block (in, pos, n);
            pos += n;
        }
    }

    int getNumResets() const { return current.getNumResets(); }

    void expectNull() const
    {
        const double db = 20.0 * std::log10 (std::max (residualPeak, 1.0e-30));
        INFO (firstDifference);
        INFO ("residual peak: " << (residualPeak > 0.0 ? std::to_string (db) + " dBFS" : std::string ("none"))
                                << ", samples compared: " << samples);
        CHECK_FALSE (nonFinite);
#if AB_NULL_BIT_EXACT
        CHECK (firstDifference.empty());
#else
        CHECK (residualPeak < kAllowedResidual);
        CHECK (current.getNumResets() == reference.getNumResets());
#endif
    }

private:
    void note (const char* what, std::size_t index, double got, double wanted)
    {
        if (! firstDifference.empty())
            return;
        std::ostringstream s;
        s.precision (10);
        s << "first difference: " << what << " at sample " << index << ": current " << got << ", reference " << wanted;
        firstDifference = s.str();
    }

    void check (const char* what, std::size_t index, float got, float wanted)
    {
        if (! std::isfinite (got) || ! std::isfinite (wanted))
        {
            nonFinite = true;
            note (what, index, static_cast<double> (got), static_cast<double> (wanted));
            return;
        }
        if (bits (got) == bits (wanted))
            return;
        note (what, index, static_cast<double> (got), static_cast<double> (wanted));
        residualPeak = std::max (residualPeak, std::abs (static_cast<double> (got) - static_cast<double> (wanted)));
    }

    // NaN is never allowed out. An infinite input sample may reach the output through the dry
    // path (the soft clipper bounds the wet, so the safety reset can come a few blocks later):
    // accept that only for that very sample, and only if both engines agree.
    void checkOutput (const char* what, std::size_t index, float got, float wanted, float input)
    {
        if (std::isinf (input) && std::isinf (got) && bits (got) == bits (wanted))
            return;
        check (what, index, got, wanted);
    }

    // Meters are not audio: an engine fed NaN/Inf may report NaN, as long as both do.
    void checkMeter (const char* what, std::size_t index, float got, float wanted)
    {
        if (std::isfinite (got) && std::isfinite (wanted))
            check (what, index, got, wanted);
        else if (bits (got) != bits (wanted) && ! (std::isnan (got) && std::isnan (wanted)))
        {
            nonFinite = true;
            note (what, index, static_cast<double> (got), static_cast<double> (wanted));
        }
    }

    ab::dsp::ShimmerEngine current;
    ab::refdsp::ShimmerEngine reference;
    std::vector<float> curL, curR, refL, refR;
    std::string firstDifference;
    double residualPeak = 0.0;
    std::size_t samples = 0;
    bool nonFinite = false;
};

/** Deterministic pseudo-random settings (modes included). */
EngineParameters randomParameters (Random& rng)
{
    EngineParameters p;
    p.mix = rng.range (0.0f, 1.0f);
    p.pitchSemitones = static_cast<float> (rng.below (25) - 12);
    p.feedback = rng.range (0.0f, 1.0f);
    p.diffusion = rng.range (0.0f, 1.0f);
    p.size = rng.range (0.0f, 1.0f);
    p.lowCutHz = rng.range (10.0f, 2000.0f);
    p.highCutHz = rng.range (500.0f, 20000.0f);
    p.modRateHz = rng.range (0.01f, 10.0f);
    p.modDepth = rng.range (0.0f, 1.0f);
    p.reverbMode = static_cast<ReverbMode> (rng.below (ab::dsp::kNumReverbModes));
    p.pitchMode = static_cast<PitchMode> (rng.below (ab::dsp::kNumPitchModes));
    p.colorMode = static_cast<ColorMode> (rng.below (ab::dsp::kNumColorModes));
    return p;
}

/** Settings for matrix entry i: given modes, the rest derived from the index. */
EngineParameters matrixParameters (int reverb, int pitch, int colour)
{
    const int index = (reverb * ab::dsp::kNumPitchModes + pitch) * ab::dsp::kNumColorModes + colour;
    Random rng (static_cast<std::uint32_t> (index) + 100u);
    auto p = randomParameters (rng);
    p.mix = 0.3f + 0.1f * static_cast<float> (index % 6);
    p.feedback = 0.9f;
    p.modDepth = 0.5f;
    p.modRateHz = 0.4f + 0.2f * static_cast<float> (index % 5);
    p.reverbMode = static_cast<ReverbMode> (reverb);
    p.pitchMode = static_cast<PitchMode> (pitch);
    p.colorMode = static_cast<ColorMode> (colour);
    return p;
}

void runNull (const EngineParameters& p, double sampleRate, const Stereo& in, const std::vector<int>& blocks = { 512 })
{
    Pair pair;
    pair.set (p);
    pair.prepare (sampleRate);
    pair.run (p, in, blocks);
    pair.expectNull();
}

} // namespace

// =============================================================================================
TEST_CASE ("Null: every reverb x pitch x colour mode", "[null]")
{
    const auto in = testSignal (48000.0, 2.0, 0.5f, 1);
    for (int reverb = 0; reverb < ab::dsp::kNumReverbModes; ++reverb)
        for (int pitch = 0; pitch < ab::dsp::kNumPitchModes; ++pitch)
            for (int colour = 0; colour < ab::dsp::kNumColorModes; ++colour)
            {
                CAPTURE (reverb, pitch, colour);
                runNull (matrixParameters (reverb, pitch, colour), 48000.0, in);
            }
}

TEST_CASE ("Null: other sample rates", "[null]")
{
    for (const double sr : { 44100.0, 88200.0, 96000.0, 192000.0 })
    {
        const auto in = testSignal (sr, 1.5, 0.5f, 2);
        for (const auto& p : { EngineParameters {}, matrixParameters (0, 3, 1), matrixParameters (1, 2, 0),
                               matrixParameters (3, 4, 1) })
        {
            CAPTURE (sr, static_cast<int> (p.reverbMode), static_cast<int> (p.pitchMode));
            runNull (p, sr, in);
        }
    }
}

TEST_CASE ("Null: block sizes", "[null]")
{
    const auto in = testSignal (48000.0, 1.5, 0.5f, 3);
    const std::vector<std::vector<int>> layouts {
        { 1 }, { 17 }, { 64 }, { 512 }, { 4096 }, { 1, 480, 7, 0, 4096, 2, 63, 129, 3 }
    };
    for (const auto& blocks : layouts)
        for (const auto& p : { EngineParameters {}, matrixParameters (0, 3, 1), matrixParameters (2, 2, 0) })
        {
            CAPTURE (blocks.front(), blocks.size(), static_cast<int> (p.reverbMode));
            runNull (p, 48000.0, in, blocks);
        }
}

TEST_CASE ("Null: parameter extremes", "[null]")
{
    SECTION ("feedback 1.0 for 20 s")
    {
        const auto in = testSignal (48000.0, 20.0, 0.8f, 4);
        auto p = matrixParameters (1, 1, 0);
        p.feedback = 1.0f;
        p.mix = 1.0f;
        runNull (p, 48000.0, in);
    }

    SECTION ("diffusion, size, mod depth and mod rate at their limits")
    {
        const auto in = testSignal (48000.0, 1.5, 0.5f, 5);
        int index = 0;
        for (const float diffusion : { 0.0f, 1.0f })
            for (const float size : { 0.0f, 1.0f })
                for (const float depth : { 0.0f, 1.0f })
                    for (const float rate : { 0.01f, 10.0f })
                    {
                        auto p = matrixParameters (index % 4, index % 5, index % 2);
                        p.diffusion = diffusion;
                        p.size = size;
                        p.modDepth = depth;
                        p.modRateHz = rate;
                        CAPTURE (diffusion, size, depth, rate);
                        runNull (p, 48000.0, in);
                        ++index;
                    }
    }

    SECTION ("loud input drives the soft clipper; mix, cuts and pitch at their limits")
    {
        const auto in = testSignal (48000.0, 2.0, 4.0f, 6);
        for (int k = 0; k < 4; ++k)
        {
            auto p = matrixParameters (k, k, k % 2);
            const bool high = (k % 2) != 0;
            p.feedback = 1.0f;
            p.mix = high ? 1.0f : 0.0f;
            p.pitchSemitones = high ? 12.0f : -12.0f;
            p.lowCutHz = high ? 2000.0f : 10.0f;
            p.highCutHz = high ? 500.0f : 20000.0f;
            CAPTURE (k);
            runNull (p, 48000.0, in);
        }
    }
}

TEST_CASE ("Null: random automation, bypass, re-prepare and reset", "[null]")
{
    for (std::uint32_t seed = 1; seed <= 4; ++seed)
    {
        CAPTURE (seed);
        Random rng (seed);
        Pair pair;
        auto p = randomParameters (rng);
        pair.set (p); // before prepare, as the plugin does

        constexpr std::array<double, 4> rates { 48000.0, 44100.0, 96000.0, 48000.0 };
        for (const double sr : rates)
        {
            pair.prepare (sr);
            const auto in = testSignal (sr, 1.0, 0.6f, seed);
            Stereo sustained = testSignal (sr, 3.0, 0.6f, seed + 10u);
            // Keep exciting the loop during the whole run.
            for (std::size_t i = 0; i < sustained.size(); ++i)
            {
                sustained.l[i] += in.l[i % in.size()];
                sustained.r[i] += in.r[i % in.size()];
            }

            std::size_t pos = 0;
            std::size_t bypassUntil = 0;
            bool bypassed = false;
            while (pos < sustained.size())
            {
                // Mostly short blocks, so that mode changes arrive while the previous one still ducks.
                const int size = rng.below (10) == 0 ? 1 + rng.below (4096) : 1 + rng.below (128);
                const auto n = std::min (static_cast<std::size_t> (size), sustained.size() - pos);

                switch (rng.below (24))
                {
                    case 0: p = randomParameters (rng); break;
                    case 1: p.reverbMode = static_cast<ReverbMode> (rng.below (ab::dsp::kNumReverbModes)); break;
                    case 2: p.pitchMode = static_cast<PitchMode> (rng.below (ab::dsp::kNumPitchModes)); break;
                    case 3: p.colorMode = static_cast<ColorMode> (rng.below (ab::dsp::kNumColorModes)); break;
                    case 4: p.feedback = rng.unit(); break;
                    case 5: p.size = rng.unit(); break;
                    case 6: p.pitchSemitones = rng.range (-12.0f, 12.0f); break;
                    case 7: p.highCutHz = rng.range (500.0f, 20000.0f); break;
                    default: break;
                }

                if (bypassed && pos >= bypassUntil)
                    pair.setBypassed (bypassed = false);
                else if (! bypassed && rng.below (150) == 0)
                {
                    pair.setBypassed (bypassed = true);
                    // 5..205 ms: both interrupted ramps and fully completed ones.
                    bypassUntil = pos + static_cast<std::size_t> (sr * static_cast<double> (rng.range (0.005f, 0.205f)));
                }
                if (rng.below (600) == 0)
                    pair.reset();

                pair.set (p);
                pair.block (sustained, pos, n);
                pos += n;
            }
            // Reset / re-prepare while bypassed must behave identically too.
            pair.setBypassed (seed % 2 == 0);
        }
        pair.expectNull();
    }
}

TEST_CASE ("Null: NaN and Inf in the input", "[null]")
{
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float inf = std::numeric_limits<float>::infinity();

    for (const int blockSize : { 1, 64, 512 })
    {
        CAPTURE (blockSize);
        auto in = testSignal (48000.0, 2.0, 0.5f, 7);
        in.l[1000] = nan;
        in.r[20000] = inf;
        in.l[40000] = -inf;
        in.r[40001] = nan;
        in.l[70000] = inf;

        const auto p = matrixParameters (2, 1, 1);
        Pair pair;
        pair.set (p);
        pair.prepare (48000.0);
        pair.run (p, in, { blockSize });
        pair.expectNull();
        CHECK (pair.getNumResets() >= 3);
    }
}

// =============================================================================================
TEST_CASE ("Real-time safety: the allocation counter sees new, delete and malloc", "[realtime]")
{
    ab::alloctest::startCounting();
    void* volatile p = ::operator new (64);
    ::operator delete (p);
    const auto counted = ab::alloctest::stopCounting();
    CHECK (counted.allocations >= 1);
    CHECK (counted.frees >= 1);

    if (ab::alloctest::countsMalloc())
    {
        ab::alloctest::startCounting();
        void* volatile m = std::malloc (64);
        std::free (m);
        const auto raw = ab::alloctest::stopCounting();
        CHECK (raw.allocations == 1);
        CHECK (raw.frees == 1);
    }
}

TEST_CASE ("Real-time safety: the engine never allocates while processing", "[realtime]")
{
    for (const double sr : { 44100.0, 192000.0 })
    {
        CAPTURE (sr);
        ab::dsp::ShimmerEngine engine;
        EngineParameters p;
        engine.setParameters (p);
        engine.prepare (sr);

        const auto in = testSignal (sr, 1.0, 0.5f, 8);
        std::vector<float> l (512), r (512);
        std::size_t pos = 0;
        const auto runBlocks = [&] (int blocks) noexcept
        {
            for (int b = 0; b < blocks; ++b)
            {
                for (std::size_t i = 0; i < l.size(); ++i)
                {
                    l[i] = in.l[(pos + i) % in.size()];
                    r[i] = in.r[(pos + i) % in.size()];
                }
                pos += l.size();
                engine.setParameters (p);
                engine.process (l.data(), r.data(), static_cast<int> (l.size()));
            }
        };
        runBlocks (4);
        const auto longEnough = static_cast<int> (sr * 0.1 / 512.0) + 2; // > every ramp

        ab::alloctest::startCounting();
        for (int reverb = 0; reverb < ab::dsp::kNumReverbModes; ++reverb)
            for (int pitch = 0; pitch < ab::dsp::kNumPitchModes; ++pitch)
                for (int colour = 0; colour < ab::dsp::kNumColorModes; ++colour)
                {
                    p = matrixParameters (reverb, pitch, colour);
                    engine.setBypassed (false);
                    runBlocks (longEnough);
                }
        engine.setBypassed (true);
        runBlocks (longEnough); // includes the one-off flush of the tank
        p.reverbMode = ReverbMode::Mono;
        runBlocks (2);
        engine.setBypassed (false);
        runBlocks (longEnough);

        for (const float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
        {
            l[10] = bad;
            engine.process (l.data(), r.data(), static_cast<int> (l.size()));
            runBlocks (2);
        }
        engine.reset();
        const auto counted = ab::alloctest::stopCounting();

        CHECK (engine.getNumResets() == 2);
        CHECK (counted.allocations == 0);
        CHECK (counted.frees == 0);
    }
}
