#include <juce_dsp/juce_dsp.h>
#include "ConsoleDSP.h"

#include <cmath>
#include <iostream>
#include <limits>

namespace
{
int failures = 0;

void expect(bool condition, const char* message)
{
    if (! condition)
    {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

template <typename Sample>
void testBaselineDSP()
{
    juce::AudioBuffer<Sample> buffer(2, 256);
    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        const auto phase = 2.0 * juce::MathConstants<double>::pi * 997.0
                         * static_cast<double>(i) / 48000.0;
        buffer.setSample(0, i, static_cast<Sample>(0.2 * std::sin(phase)));
        buffer.setSample(1, i, static_cast<Sample>(0.1 * std::cos(phase)));
    }

    ssl9000::DynamicSaturation dsp;
    dsp.prepare(48000.0);
    dsp.process(buffer, 0.0, 1.0);

    for (int channel = 0; channel < 2; ++channel)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            expect(std::isfinite(static_cast<double>(buffer.getSample(channel, i))),
                   "baseline DSP output must remain finite");
}

template <typename Sample>
void testOversamplingApi(size_t stages)
{
    // JUCE's constructor takes log2(factor): 1 stage = 2x, 2 stages = 4x.
    juce::dsp::Oversampling<Sample> oversampler(
        2, stages, juce::dsp::Oversampling<Sample>::filterHalfBandFIREquiripple,
        true, true);
    constexpr int blockSize = 256;
    oversampler.initProcessing(static_cast<size_t>(blockSize));

    juce::AudioBuffer<Sample> buffer(2, blockSize);
    for (int i = 0; i < blockSize; ++i)
    {
        const auto phase = 2.0 * juce::MathConstants<double>::pi * 17000.0
                         * static_cast<double>(i) / 48000.0;
        buffer.setSample(0, i, static_cast<Sample>(0.25 * std::sin(phase)));
        buffer.setSample(1, i, static_cast<Sample>(0.25 * std::sin(phase * 1.13)));
    }

    juce::dsp::AudioBlock<Sample> outputBlock(buffer);
    juce::dsp::AudioBlock<const Sample> inputBlock(buffer);
    auto oversampledBlock = oversampler.processSamplesUp(inputBlock);

    for (size_t channel = 0; channel < oversampledBlock.getNumChannels(); ++channel)
        for (size_t sample = 0; sample < oversampledBlock.getNumSamples(); ++sample)
        {
            const auto value = static_cast<double>(oversampledBlock.getSample(channel, sample));
            oversampledBlock.setSample(channel, sample,
                static_cast<Sample>(std::tanh(value * 3.0)));
        }

    oversampler.processSamplesDown(outputBlock);
    expect(std::isfinite(static_cast<double>(oversampler.getLatencyInSamples())),
           "oversampler latency must be finite");
    expect(oversampler.getLatencyInSamples() >= static_cast<Sample>(0),
           "oversampler latency must not be negative");

    for (int channel = 0; channel < 2; ++channel)
        for (int i = 0; i < blockSize; ++i)
            expect(std::isfinite(static_cast<double>(buffer.getSample(channel, i))),
                   "oversampled output must remain finite");

    oversampler.reset();
}
}

int main()
{
    testBaselineDSP<float>();
    testBaselineDSP<double>();
    testOversamplingApi<float>(1);  // 2x
    testOversamplingApi<float>(2);  // 4x
    testOversamplingApi<double>(1);
    testOversamplingApi<double>(2);

    if (failures != 0)
    {
        std::cerr << failures << " DSP validation assertion(s) failed.\n";
        return 1;
    }

    std::cout << "DSP baseline and JUCE 8 oversampling API smoke tests passed.\n";
    return 0;
}
