// The audio callbacks of the plugin must not touch the heap.

#include <limits>

#include "AllocationCounter.h"
#include "PluginTestHelpers.h"

using namespace ab::plugintest;
namespace id = ab::params::id;

namespace
{
    /** Calls one audio callback several times and returns the heap traffic of those calls only. */
    ab::alloctest::Counts countCallbacks (AuroraBloomProcessor& p, juce::AudioBuffer<float>& buffer,
                                          const Signal& in, bool bypassed, int calls)
    {
        juce::MidiBuffer midi;
        ab::alloctest::Counts total;
        for (int c = 0; c < calls; ++c)
        {
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                for (int i = 0; i < buffer.getNumSamples(); ++i)
                    buffer.setSample (ch, i, (ch == 0 ? in.l : in.r)[static_cast<size_t> (c * 512 + i) % in.size()]);

            ab::alloctest::startCounting();
            if (bypassed)
                p.processBlockBypassed (buffer, midi);
            else
                p.processBlock (buffer, midi);
            const auto counted = ab::alloctest::stopCounting();
            total.allocations += counted.allocations;
            total.frees += counted.frees;
        }
        return total;
    }
} // namespace

TEST_CASE ("Real-time safety: processBlock and processBlockBypassed never allocate", "[realtime]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    const auto in = noiseBurst (48000, 48000, 0.5f);

    for (const int inChannels : { 2, 1 })
    {
        CAPTURE (inChannels);
        AuroraBloomProcessor p;
        prepareStereo (p, kSampleRate, kBlock, inChannels);
        juce::AudioBuffer<float> buffer (2, kBlock);
        countCallbacks (p, buffer, in, false, 4); // warm-up

        const auto expectClean = [&] (const char* stage, bool bypassed, int calls)
        {
            const auto counted = countCallbacks (p, buffer, in, bypassed, calls);
            INFO (stage);
            CHECK (counted.allocations == 0);
            CHECK (counted.frees == 0);
        };

        expectClean ("steady state", false, 20);

        // Parameter changes come from outside the counted region, as from a UI or automation.
        for (int reverb = 0; reverb < ab::dsp::kNumReverbModes; ++reverb)
            for (int pitch = 0; pitch < ab::dsp::kNumPitchModes; ++pitch)
                for (int colour = 0; colour < ab::dsp::kNumColorModes; ++colour)
                {
                    applySettings (p, { { id::reverbMode, static_cast<float> (reverb) },
                                        { id::pitchMode, static_cast<float> (pitch) },
                                        { id::colorMode, static_cast<float> (colour) },
                                        { id::mix, 0.2f + 0.1f * static_cast<float> (pitch) },
                                        { id::pitch, static_cast<float> (pitch * 5 - 12) },
                                        { id::feedback, 0.9f },
                                        { id::size, 0.25f * static_cast<float> (reverb) },
                                        { id::diffusion, colour == 0 ? 0.3f : 0.9f },
                                        { id::lowCut, 50.0f + 100.0f * static_cast<float> (pitch) },
                                        { id::highCut, 2000.0f + 3000.0f * static_cast<float> (reverb) },
                                        { id::modRate, 0.5f + static_cast<float> (pitch) },
                                        { id::modDepth, 0.25f * static_cast<float> (pitch) } });
                    CAPTURE (reverb, pitch, colour);
                    expectClean ("mode change", false, 6);
                }

        expectClean ("bypass", true, 20);
        setPlain (p, id::reverbMode, 0.0f);
        expectClean ("parameter change while bypassed", true, 3);
        expectClean ("leaving bypass", false, 20);

        auto bad = in;
        bad.l[100] = std::numeric_limits<float>::quiet_NaN();
        const auto counted = countCallbacks (p, buffer, bad, false, 2);
        CHECK (counted.allocations == 0);
        CHECK (counted.frees == 0);
        expectClean ("after NaN recovery", false, 4);
    }
}
