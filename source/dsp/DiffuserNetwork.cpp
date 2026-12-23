#include "DiffuserNetwork.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace ab::dsp
{

std::uint32_t DiffuserNetwork::lineLength (float baseLength48k) const noexcept
{
    // Longest delay the stage can ask for (random LFO overshoot included), as a power of two.
    const double srScale = sampleRate / static_cast<double> (kReferenceSampleRate);
    const double longest = static_cast<double> (baseLength48k) * srScale
                         + static_cast<double> (kMaxModDepthSamples48k) * srScale * 1.5 + 16.0;
    return std::max (kMinLineLength, std::bit_ceil (static_cast<std::uint32_t> (std::ceil (longest))));
}

void DiffuserNetwork::prepare (double newSampleRate)
{
    sampleRate = newSampleRate;
    lfos.setSampleRate (sampleRate);
    maxDelay = static_cast<float> (lineLength (maxStageLength()) - 4u);

    // The lines share one write index, so equally aligned lines would all map to the same few
    // cache sets; a different start offset per line keeps them apart.
    constexpr std::uint32_t kStagger = 5 * 16; // samples (5 cache lines)
    std::uint32_t total = 0;
    for (std::size_t lane = 0; lane < kMaxLanes; ++lane)
    {
        float longest = 0.0f;
        for (const auto& spec : kReverbModes)
            longest = std::max (longest, lane % 2 == 0 ? spec.left[lane / 2] : spec.right[lane / 2]);

        offset[lane] = total;
        total += lineLength (longest) + kGuard + kStagger;
    }
    storage.assign (total, 0.0f);
}

void DiffuserNetwork::setMode (ReverbMode newMode) noexcept
{
    const auto& spec = getModeSpec (newMode);
    numStageLanes = 2 * static_cast<std::size_t> (spec.numStages);
    numLanes = (numStageLanes + 3) & ~static_cast<std::size_t> (3);
    writePos = 0;

    // Fixed seeds: identical output after every reset (reproducible renders and tests).
    FastRandom seeder (0xA5B1C3D7u);
    const auto srScale = static_cast<float> (sampleRate / static_cast<double> (kReferenceSampleRate));
    for (std::size_t stage = 0; stage < kMaxStages; ++stage)
    {
        const std::size_t l = 2 * stage, r = l + 1;
        baseLength[l] = spec.left[stage] * srScale;
        baseLength[r] = spec.right[stage] * srScale;

        // Each line only uses (and clears) as much memory as this mode needs.
        const std::uint32_t lengthL = lineLength (spec.left[stage]);
        const std::uint32_t lengthR = lineLength (spec.right[stage]);
        mask[l] = lengthL - 1u;
        mask[r] = lengthR - 1u;
        if (l < numLanes)
        {
            std::fill_n (storage.data() + offset[l], lengthL + kGuard, 0.0f);
            std::fill_n (storage.data() + offset[r], lengthR + kGuard, 0.0f);
        }

        // Individual LFO rates spread over 0.8x .. 1.25x of Mod Rate.
        const float factorL = 0.8f + 0.45f * seeder.nextFloat();
        const float factorR = 0.8f + 0.45f * seeder.nextFloat();
        lfos.restart (l, seeder.nextU32(), factorL);
        lfos.restart (r, seeder.nextU32(), factorR);
    }
    lfos.setRate (1.0f);
}

void DiffuserNetwork::setModulationRate (float rateHz) noexcept
{
    lfos.setRate (rateHz);
}

void DiffuserNetwork::mirrorGuard() noexcept
{
    for (std::size_t lane = 0; lane < numStageLanes; ++lane)
    {
        const std::uint32_t pos = writePos & mask[lane];
        if (pos < kGuard)
            storage[offset[lane] + mask[lane] + 1u + pos] = storage[offset[lane] + pos];
    }
}

} // namespace ab::dsp
