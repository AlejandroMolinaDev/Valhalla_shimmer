// CPU benchmark: current engine vs the frozen reference (tests/reference). Not a ctest.

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

#include "EngineConversion.h"

namespace
{

using ab::dsp::ColorMode;
using ab::dsp::EngineParameters;
using ab::dsp::PitchMode;
using ab::dsp::ReverbMode;

constexpr int kRepetitions = 5;
constexpr double kSeconds = 4.0;

struct Case
{
    const char* name;
    EngineParameters params;
    double sampleRate = 48000.0;
    int block = 512;
    bool silentTail = false; // excite first, then time silent input
};

volatile double sink = 0.0; // keeps the output observable

std::vector<float> noise (std::size_t n, std::uint32_t seed)
{
    std::vector<float> v (n);
    for (auto& x : v)
    {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        x = 0.25f * (static_cast<float> (seed >> 8) * (2.0f / 16777216.0f) - 1.0f);
    }
    return v;
}

/** Nanoseconds per stereo sample for one run of a fresh engine. */
template <typename Engine, typename Params>
double timeOnce (const Case& c, const Params& params, const std::vector<float>& inL, const std::vector<float>& inR)
{
    Engine engine;
    engine.setParameters (params);
    engine.prepare (c.sampleRate);

    const auto run = [&] (std::vector<float>& l, std::vector<float>& r)
    {
        for (std::size_t pos = 0; pos < l.size(); pos += static_cast<std::size_t> (c.block))
        {
            const auto n = static_cast<int> (std::min (static_cast<std::size_t> (c.block), l.size() - pos));
            engine.setParameters (params); // once per block, like the plugin
            engine.process (l.data() + pos, r.data() + pos, n);
        }
    };

    // Untimed warm-up: fills the delay lines and caches.
    const auto warm = static_cast<std::ptrdiff_t> (c.sampleRate * 1.0);
    std::vector<float> wl (inL.begin(), inL.begin() + warm), wr (inR.begin(), inR.begin() + warm);
    run (wl, wr);

    auto l = inL;
    auto r = inR;
    if (c.silentTail)
    {
        std::fill (l.begin(), l.end(), 0.0f);
        std::fill (r.begin(), r.end(), 0.0f);
    }

    const auto start = std::chrono::steady_clock::now();
    run (l, r);
    const auto stop = std::chrono::steady_clock::now();

    double sum = 0.0;
    for (std::size_t i = 0; i < l.size(); i += 97)
        sum += static_cast<double> (l[i]) + static_cast<double> (r[i]);
    sink = sink + sum;

    return std::chrono::duration<double, std::nano> (stop - start).count() / static_cast<double> (l.size());
}

EngineParameters settings (ReverbMode reverb, PitchMode pitch, ColorMode colour)
{
    EngineParameters p;
    p.reverbMode = reverb;
    p.pitchMode = pitch;
    p.colorMode = colour;
    return p;
}

} // namespace

int main()
{
    std::vector<Case> cases;
    cases.push_back ({ "default", {} });
    cases.push_back ({ "Big + Dual + Dark, fb 1", settings (ReverbMode::BigStereo, PitchMode::Dual, ColorMode::Dark) });
    cases.back().params.feedback = 1.0f;
    cases.push_back ({ "Mono + DualReverse + Dark, depth 1",
                       settings (ReverbMode::Mono, PitchMode::DualReverse, ColorMode::Dark) });
    cases.back().params.modDepth = 1.0f;
    cases.push_back ({ "Small + Bypass pitch",
                       settings (ReverbMode::SmallStereo, PitchMode::Bypass, ColorMode::Bright) });
    cases.push_back ({ "Mono + Single", settings (ReverbMode::Mono, PitchMode::Single, ColorMode::Bright) });
    cases.push_back ({ "default at 96 kHz", {}, 96000.0 });
    cases.push_back ({ "default, 32-sample blocks", {}, 48000.0, 32 });
    cases.push_back ({ "default, 1-sample blocks", {}, 48000.0, 1 });
    cases.push_back ({ "default, tail in silence", {}, 48000.0, 512, true });

    std::printf ("%-36s | %21s | %21s | %8s\n", "", "reference", "current", "");
    std::printf ("%-36s | %10s %10s | %10s %10s | %8s\n", "case", "ns/sample", "% core", "ns/sample", "% core",
                 "speed-up");

    for (const auto& c : cases)
    {
        const auto n = static_cast<std::size_t> (c.sampleRate * kSeconds);
        const auto inL = noise (n, 0x1234567u);
        const auto inR = noise (n, 0x89ABCDEu);

        double ref = std::numeric_limits<double>::max();
        double cur = std::numeric_limits<double>::max();
        for (int i = 0; i < kRepetitions; ++i) // interleaved, so that both see the same machine load
        {
            ref = std::min (ref, timeOnce<ab::refdsp::ShimmerEngine> (c, ab::test::toReference (c.params), inL, inR));
            cur = std::min (cur, timeOnce<ab::dsp::ShimmerEngine> (c, c.params, inL, inR));
        }

        const auto percent = [&] (double ns) { return ns * c.sampleRate * 1.0e-7; };
        std::printf ("%-36s | %10.1f %10.3f | %10.1f %10.3f | %7.2fx\n", c.name, ref, percent (ref), cur,
                     percent (cur), ref / cur);
        std::fflush (stdout);
    }
    return 0;
}
