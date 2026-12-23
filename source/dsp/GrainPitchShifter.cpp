#include "GrainPitchShifter.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace ab::dsp
{

void GrainPitchShifter::prepare (double newSampleRate, std::uint32_t newSeed)
{
    sampleRate = newSampleRate;
    seed = newSeed;
    baseGrainSamples = kBaseGrainMs * 0.001 * sampleRate;
    offsetJitterSamples = kOffsetJitterMs * 0.001 * sampleRate;
    minDelaySamples = kMinDelayMs * 0.001 * sampleRate + 4.0;

    // Worst case is a reverse grain: it starts at most minDelay + offsetJitter behind the write
    // head and recedes by (1 + ratio) samples per sample over the longest possible grain.
    const double longestGrain = baseGrainSamples * (1.0 + kGrainJitter);
    const double longest = minDelaySamples + offsetJitterSamples
                         + (1.0 + static_cast<double> (kMaxRatio)) * longestGrain + 16.0;
    const auto length = std::bit_ceil (static_cast<std::uint32_t> (std::ceil (longest)) + 8u);
    line.assign (length + kGuard, 0.0f);
    mask = length - 1u;
    maxDelay = static_cast<float> (length - 4u);
    window = &WindowTable::get();
    reset();
}

void GrainPitchShifter::reset() noexcept
{
    std::fill (line.begin(), line.end(), 0.0f);
    writePos = 0;
    rng.setSeed (seed);
    for (auto& v : voices)
        v.clear();
    setSemitones (semitones);
}

void GrainPitchShifter::setSemitones (float newSemitones) noexcept
{
    semitones = newSemitones;
    const float ratio = std::exp2 (semitones / 12.0f);
    voices[0].ratio = ratio;
    voices[1].ratio = 1.0f / ratio;
}

// =============================================================================================
GrainPitchShifter::WindowTable::WindowTable() noexcept
{
    const auto hann = [] (std::size_t i)
    {
        const double phase = static_cast<double> (std::min (i, kSize)) / static_cast<double> (kSize);
        return static_cast<float> (0.5 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * phase));
    };
    for (std::size_t i = 0; i < nodes.size(); ++i)
        nodes[i] = { { hann (i), hann (i + 1) - hann (i) } };
}

const GrainPitchShifter::WindowTable& GrainPitchShifter::WindowTable::get() noexcept
{
    static const WindowTable table; // first used in prepare(), never on the audio thread
    return table;
}

void GrainPitchShifter::Voice::park (std::size_t lane) noexcept
{
    active[lane] = false;
    delay[lane] = delayRate[lane] = 0.0;
    phase[lane] = phaseInc[lane] = 0.0f;
}

void GrainPitchShifter::Voice::clear() noexcept
{
    for (std::size_t lane = 0; lane < kLanes; ++lane)
        park (lane);
    samplesToNext = 0.0;
    enabled = false;
}

void GrainPitchShifter::retireGrains (Voice& voice) noexcept
{
    for (std::size_t lane = 0; lane < kLanes; ++lane)
        if (voice.phase[lane] >= 1.0f)
            voice.park (lane);
}

void GrainPitchShifter::spawn (Voice& voice) noexcept
{
    // Pick a free slot; if all are busy (only possible with extreme jitter) steal the grain
    // closest to its end, where the window is near zero.
    std::size_t slot = 0;
    float latestPhase = -1.0f;
    for (std::size_t lane = 0; lane < kLanes; ++lane)
    {
        if (! voice.active[lane])
        {
            slot = lane;
            break;
        }
        if (voice.phase[lane] > latestPhase)
        {
            latestPhase = voice.phase[lane];
            slot = lane;
        }
    }

    const double length = baseGrainSamples * (1.0 + kGrainJitter * static_cast<double> (rng.nextBipolar()));
    const double offset = minDelaySamples + offsetJitterSamples * static_cast<double> (rng.nextFloat());
    const auto r = static_cast<double> (voice.ratio);

    if (reverse)
    {
        // Read backwards: the read head recedes from the write head at (1 + r) samples/sample.
        voice.delay[slot] = offset;
        voice.delayRate[slot] = 1.0 + r;
    }
    else
    {
        // Forward: delay shrinks by (r - 1) per sample when shifting up, grows when shifting down.
        voice.delay[slot] = offset + std::max (0.0, (r - 1.0) * length);
        voice.delayRate[slot] = 1.0 - r;
    }
    voice.phase[slot] = 0.0f;
    voice.phaseInc[slot] = static_cast<float> (1.0 / length);
    voice.active[slot] = true;

    // Next grain after ~half this grain's length (±20 %): the average window overlap stays at
    // unity gain while the exact spawn times remain irregular.
    voice.samplesToNext += 0.5 * length * (1.0 + 0.2 * static_cast<double> (rng.nextBipolar()));
}

} // namespace ab::dsp
