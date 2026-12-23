#pragma once

#include <array>
#include <cmath>
#include <cstddef>

#include "Simd.h"
#include "Smoothers.h"

namespace ab::dsp
{

/** 2nd-order topology-preserving-transform state-variable filter (Zavalishin / Simper) for a
    stereo pair: left and right share the coefficients and run in two lanes.
    Unlike direct-form biquads it stays well behaved when its cutoff is modulated, which
    matters because Low Cut and High Cut are swept by the user while the loop rings. */
class StereoSvf
{
public:
    void setCoefficients (double cutoffHz, double sampleRate, double q) noexcept;
    void reset() noexcept { ic1 = ic2 = Float4::all (0.0f); }

    Float4 lowpass (Float4 x) noexcept
    {
        Float4 low, band;
        tick (x, low, band);
        return low;
    }

    Float4 highpass (Float4 x) noexcept
    {
        Float4 low, band;
        tick (x, low, band);
        return x - k * band - low;
    }

private:
    void tick (Float4 x, Float4& low, Float4& band) noexcept
    {
        const Float4 v3 = x - ic2;
        const Float4 v1 = a1 * ic1 + a2 * v3;
        const Float4 v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = (v1 + v1) - ic1;
        ic2 = (v2 + v2) - ic2;
        low = v2;
        band = v1;
    }

    Float4 k = Float4::all (1.41421356f), a1 = Float4::all (1.0f), a2 = Float4::all (0.0f), a3 = Float4::all (0.0f);
    Float4 ic1 = Float4::all (0.0f), ic2 = Float4::all (0.0f);
};

/** In-loop filtering for one channel pair (lanes 0 and 1):

        LowCut (12 dB/oct high-pass) -> HighCut (12 dB/oct low-pass) -> Color

    Color = Bright leaves the full bandwidth (only High Cut limits it); Color = Dark adds a steep
    8th-order Butterworth low-pass (~9-11 kHz depending on the reverb mode), emulating late-70s /
    early-80s digital reverbs and taming the aliasing that pitch shifting builds up over many
    recirculations. Bright <-> Dark is a 20 ms crossfade. Cutoffs glide in the log-frequency
    domain (50 ms) and coefficients are recomputed per sample only while gliding. */
class LoopFilters
{
public:
    void prepare (double sampleRate) noexcept;
    void reset() noexcept;

    void setLowCut (float hz) noexcept { lowCutLog.setTarget (std::log (hz)); }
    void setHighCut (float hz) noexcept { highCutLog.setTarget (std::log (hz)); }
    void setDark (bool shouldBeDark) noexcept { darkMix.setTarget (shouldBeDark ? 1.0f : 0.0f); }
    void setDarkCutoff (float hz) noexcept; // changes immediately (called while the wet is ducked)

    /** Jump all smoothers to their targets (after reset / prepare). */
    void snap() noexcept;

    Float4 process (Float4 in) noexcept
    {
        if (lowCutLog.isSmoothing())
            updateLowCut (lowCutLog.next());
        if (highCutLog.isSmoothing())
            updateHighCut (highCutLog.next());

        const Float4 bright = highCut.lowpass (lowCut.highpass (in));

        const float dark = darkMix.next();
        if (dark > 0.0f || darkMix.getTarget() > 0.0f)
        {
            if (! darkActive)
            {
                for (auto& f : darkSections)
                    f.reset();
                darkActive = true;
            }
            Float4 filtered = bright;
            for (auto& f : darkSections)
                filtered = f.lowpass (filtered);
            return bright + Float4::all (dark) * (filtered - bright);
        }

        darkActive = false;
        return bright;
    }

private:
    static constexpr std::size_t kDarkSections = 4; // 4 x 2nd order = 8th-order Butterworth

    void updateLowCut (float logHz) noexcept;
    void updateHighCut (float logHz) noexcept;

    double sampleRate = 48000.0;
    StereoSvf lowCut, highCut;
    std::array<StereoSvf, kDarkSections> darkSections;
    LinearSmoother lowCutLog, highCutLog, darkMix;
    float darkCutoffHz = 10000.0f;
    bool darkActive = false;
};

} // namespace ab::dsp
