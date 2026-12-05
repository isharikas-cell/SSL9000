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


template <typename Sample>
void testSD1Overdrive()
{
    {
        juce::AudioBuffer<Sample> dry(2, 512);
        for (int i = 0; i < dry.getNumSamples(); ++i) {
            const auto value = static_cast<Sample>(0.6 * std::sin(0.031 * i));
            dry.setSample(0, i, value);
            dry.setSample(1, i, static_cast<Sample>(-0.7 * value));
        }
        juce::AudioBuffer<Sample> reference(2, 512);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < dry.getNumSamples(); ++i)
                reference.setSample(ch, i, dry.getSample(ch, i));
        ssl9000::SD1Overdrive dryDsp, drivenDsp;
        dryDsp.prepare(48000.0);
        drivenDsp.prepare(48000.0);
        dryDsp.process(reference, -12.0, 0.0, 100.0, 0.0);
        drivenDsp.process(dry, -12.0, 100.0, 100.0, 0.0);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < dry.getNumSamples(); ++i)
                expect(dry.getSample(ch, i) == reference.getSample(ch, i),
                    "Mix at zero must bypass overdrive while fixed filters stay active");
    }

    {
        constexpr int samples = 4096;
        juce::AudioBuffer<Sample> driven(2, samples);
        for (int i = 0; i < samples; ++i) {
            const auto value = static_cast<Sample>(0.9 * std::sin(
                2.0 * juce::MathConstants<double>::pi * 997.0 * i / 48000.0));
            driven.setSample(0, i, value);
            driven.setSample(1, i, value);
        }
        ssl9000::SD1Overdrive dsp;
        dsp.prepare(48000.0);
        dsp.process(driven, -12.0, 100.0, 50.0, 100.0);
        double maximum = 0.0;
        bool changed = false;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < samples; ++i) {
                const double value = static_cast<double>(driven.getSample(ch, i));
                expect(std::isfinite(value), "distortion output must remain finite");
                maximum = juce::jmax(maximum, std::abs(value));
                const double input = 0.9 * std::sin(
                    2.0 * juce::MathConstants<double>::pi * 997.0 * i / 48000.0);
                changed = changed || std::abs(value - input) > 0.01;
            }
        expect(maximum <= 1.0001, "SD-1 soft clipper must bound full-scale peaks");
        expect(changed, "SD-1 overdrive must alter a signal above its threshold");
    }
}

template <typename Sample>
void testSD1LowCutBelow20()
{
    constexpr int samples = 16384;
    constexpr double sampleRate = 96000.0;
    constexpr double frequency = 10.0;
    juce::AudioBuffer<Sample> signal(2, samples);
    for (int i = 0; i < samples; ++i) {
        const auto value = static_cast<Sample>(0.2 * std::sin(
            2.0 * juce::MathConstants<double>::pi * frequency * i / sampleRate));
        signal.setSample(0, i, value);
        signal.setSample(1, i, value);
    }
    ssl9000::SD1Overdrive dsp;
    dsp.prepare(sampleRate);
    dsp.process(signal, -12.0, 0.0, 50.0, 0.0);
    double inputEnergy = 0.0, outputEnergy = 0.0;
    for (int i = samples / 2; i < samples; ++i) {
        const double input = 0.2 * std::sin(
            2.0 * juce::MathConstants<double>::pi * frequency * i / sampleRate);
        const double output = static_cast<double>(signal.getSample(0, i));
        inputEnergy += input * input;
        outputEnergy += output * output;
    }
    const double ratio = std::sqrt(outputEnergy / inputEnergy);
    expect(ratio < 0.25,
        "SD-1 fixed low-cut must attenuate frequencies below 20 Hz");
}

template <typename Sample>
void testSD1HighCutAbove20k()
{
    constexpr int samples = 8192;
    constexpr double sampleRate = 96000.0;
    constexpr double frequency = 24000.0;
    juce::AudioBuffer<Sample> signal(2, samples);
    for (int i = 0; i < samples; ++i) {
        const auto value = static_cast<Sample>(0.2 * std::sin(
            2.0 * juce::MathConstants<double>::pi * frequency * i / sampleRate));
        signal.setSample(0, i, value);
        signal.setSample(1, i, value);
    }

    ssl9000::SD1Overdrive dsp;
    dsp.prepare(sampleRate);
    // Verify the fixed 20 kHz high-cut remains active at fully dry Mix.
    dsp.process(signal, -12.0, 0.0, 100.0, 0.0);

    double inputEnergy = 0.0, outputEnergy = 0.0;
    for (int i = samples / 2; i < samples; ++i) {
        const double input = 0.2 * std::sin(
            2.0 * juce::MathConstants<double>::pi * frequency * i / sampleRate);
        const double output = static_cast<double>(signal.getSample(0, i));
        inputEnergy += input * input;
        outputEnergy += output * output;
    }
    const double ratio = std::sqrt(outputEnergy / inputEnergy);
    expect(ratio < 0.25,
        "SD-1 output must strongly attenuate frequencies above 20 kHz");
}

int main()
{
    testBaselineDSP<float>();
    testBaselineDSP<double>();
    testSD1Overdrive<float>();
    testSD1Overdrive<double>();
    testSD1LowCutBelow20<float>();
    testSD1LowCutBelow20<double>();
    testSD1HighCutAbove20k<float>();
    testSD1HighCutAbove20k<double>();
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
