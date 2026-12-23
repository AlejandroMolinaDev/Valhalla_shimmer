#pragma once

// Shared by NullTests and ab_bench: current engine (ab::dsp) vs frozen reference (ab::refdsp).

#include "dsp/ShimmerEngine.h"
#include "reference/ShimmerEngine.h"

namespace ab::test
{

inline refdsp::EngineParameters toReference (const dsp::EngineParameters& p) noexcept
{
    refdsp::EngineParameters r;
    r.mix = p.mix;
    r.pitchSemitones = p.pitchSemitones;
    r.feedback = p.feedback;
    r.diffusion = p.diffusion;
    r.size = p.size;
    r.lowCutHz = p.lowCutHz;
    r.highCutHz = p.highCutHz;
    r.modRateHz = p.modRateHz;
    r.modDepth = p.modDepth;
    r.reverbMode = static_cast<refdsp::ReverbMode> (p.reverbMode);
    r.pitchMode = static_cast<refdsp::PitchMode> (p.pitchMode);
    r.colorMode = static_cast<refdsp::ColorMode> (p.colorMode);
    return r;
}

} // namespace ab::test
