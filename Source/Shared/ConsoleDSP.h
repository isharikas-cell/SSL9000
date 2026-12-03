#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <cmath>

namespace ssl9000 {

// DSP state and intermediate calculations use double precision.
class DynamicSaturation {
public:
    void prepare(double sampleRate) noexcept {
        const double sr = sampleRate > 1.0 ? sampleRate : 44100.0;
        attackCoeff = std::exp(-1.0 / (0.008 * sr));
        releaseCoeff = std::exp(-1.0 / (0.120 * sr));
        envelope = 0.0;
    }

    void setSampleRate(double sampleRate) noexcept {
        const double sr = sampleRate > 1.0 ? sampleRate : 44100.0;
        attackCoeff = std::exp(-1.0 / (0.008 * sr));
        releaseCoeff = std::exp(-1.0 / (0.120 * sr));
    }

    template <typename SampleType>
    void process(juce::dsp::AudioBlock<SampleType> block,
                 double drive, double width,
                 double thresholdDb = -24.0) noexcept {
        if (block.getNumChannels() < 2)
            return;

        auto* left = block.getChannelPointer(0);
        auto* right = block.getChannelPointer(1);
        const double driveAmount = juce::jlimit(0.0, 1.0, drive / 18.0);
        const double maxCurve = 1.0 + driveAmount * 8.0;
        const double sideGain = juce::jlimit(0.0, 2.0, width);
        const double threshold = std::pow(10.0, juce::jlimit(-60.0, 0.0, thresholdDb) / 20.0);
        constexpr double kneeRange = 0.12;

        for (int i = 0; i < static_cast<int>(block.getNumSamples()); ++i) {
            const double inL = static_cast<double>(left[i]);
            const double inR = static_cast<double>(right[i]);
            const double detector = juce::jmax(std::abs(inL), std::abs(inR));
            const double coeff = detector > envelope ? attackCoeff : releaseCoeff;
            envelope = coeff * envelope + (1.0 - coeff) * detector;

            const double activity = juce::jlimit(0.0, 1.0, (envelope - threshold) / kneeRange);
            const double saturation = driveAmount * activity;
            const double curve = 1.0 + saturation * (maxCurve - 1.0);
            const double mid = 0.5 * (inL + inR);
            const double side = 0.5 * (inL - inR) * sideGain;
            const double dryL = mid + side;
            const double dryR = mid - side;
            const double shapedL = std::tanh(dryL * curve) / curve;
            const double shapedR = std::tanh(dryR * curve) / curve;
            left[i] = static_cast<SampleType>(dryL + saturation * (shapedL - dryL));
            right[i] = static_cast<SampleType>(dryR + saturation * (shapedR - dryR));
        }
    }

    template <typename SampleType>
    void process(juce::AudioBuffer<SampleType>& buffer,
                 double drive, double width,
                 double thresholdDb = -24.0) noexcept
    {
        process(juce::dsp::AudioBlock<SampleType>(buffer), drive, width, thresholdDb);
    }

private:
    double envelope = 0.0;
    double attackCoeff = 0.0;
    double releaseCoeff = 0.0;
};


 
// DS-1-inspired distortion stage: thresholded clipping, post-distortion tilt tone,
// and parallel dry/wet blend. All state is preallocated and uses double precision.
class DS1Distortion {
public:
    void prepare(double sampleRate) noexcept {
        setSampleRate(sampleRate);
        threshold.setCurrentAndTargetValue(std::pow(10.0, -12.0 / 20.0));
        amount.setCurrentAndTargetValue(0.0);
        tone.setCurrentAndTargetValue(0.5);
        mix.setCurrentAndTargetValue(0.0);
        lowState[0] = lowState[1] = 0.0;
    }

    void setSampleRate(double newSampleRate) noexcept {
        sampleRate = newSampleRate > 1.0 ? newSampleRate : 44100.0;
        toneLowpassCoeff = std::exp(-2.0 * juce::MathConstants<double>::pi * 1200.0 / sampleRate);
        threshold.reset(sampleRate, 0.02);
        amount.reset(sampleRate, 0.02);
        tone.reset(sampleRate, 0.02);
        mix.reset(sampleRate, 0.02);
    }

    template <typename SampleType>
    void process(juce::dsp::AudioBlock<SampleType> block,
                 double thresholdDb, double distortionAmount,
                 double toneValue, double mixValue) noexcept {
        if (block.getNumChannels() < 2)
            return;

        threshold.setTargetValue(std::pow(10.0, juce::jlimit(-48.0, 0.0, thresholdDb) / 20.0));
        amount.setTargetValue(juce::jlimit(0.0, 100.0, distortionAmount) / 100.0);
        tone.setTargetValue(juce::jlimit(0.0, 100.0, toneValue) / 100.0);
        mix.setTargetValue(juce::jlimit(0.0, 100.0, mixValue) / 100.0);

        auto* left = block.getChannelPointer(0);
        auto* right = block.getChannelPointer(1);
        for (size_t i = 0; i < block.getNumSamples(); ++i) {
            const double thresholdLevel = threshold.getNextValue();
            const double amountValue = amount.getNextValue();
            const double tonePosition = tone.getNextValue();
            const double wetMix = mix.getNextValue();
            const double drive = 1.0 + amountValue * 39.0;
            const double denominator = 1.0 - std::exp(-drive);
            const double highGain = 0.25 + 1.5 * tonePosition;

            const double inputL = static_cast<double>(left[i]);
            const double inputR = static_cast<double>(right[i]);
            const double clippedL = clip(inputL, thresholdLevel, amountValue, drive, denominator);
            const double clippedR = clip(inputR, thresholdLevel, amountValue, drive, denominator);

            lowState[0] = toneLowpassCoeff * lowState[0] + (1.0 - toneLowpassCoeff) * clippedL;
            lowState[1] = toneLowpassCoeff * lowState[1] + (1.0 - toneLowpassCoeff) * clippedR;
            const double tonedL = lowState[0] + (clippedL - lowState[0]) * highGain;
            const double tonedR = lowState[1] + (clippedR - lowState[1]) * highGain;

            left[i] = static_cast<SampleType>(inputL + wetMix * (tonedL - inputL));
            right[i] = static_cast<SampleType>(inputR + wetMix * (tonedR - inputR));
        }
    }

    template <typename SampleType>
    void process(juce::AudioBuffer<SampleType>& buffer,
                 double thresholdDb, double distortionAmount,
                 double toneValue, double mixValue) noexcept {
        process(juce::dsp::AudioBlock<SampleType>(buffer),
                thresholdDb, distortionAmount, toneValue, mixValue);
    }

private:
    static double clip(double input, double thresholdLevel, double amountValue,
                       double drive, double denominator) noexcept {
        const double magnitude = std::abs(input);
        if (amountValue <= 1.0e-6 || magnitude <= thresholdLevel)
            return input;

        const double headroom = juce::jmax(1.0e-6, 1.0 - thresholdLevel);
        const double over = juce::jlimit(0.0, 1.0, (magnitude - thresholdLevel) / headroom);
        const double shaped = thresholdLevel + headroom
            * (1.0 - std::exp(-drive * over)) / denominator;
        return std::copysign(shaped, input);
    }

    double sampleRate = 44100.0;
    double toneLowpassCoeff = 0.0;
    double lowState[2] { 0.0, 0.0 };
    juce::SmoothedValue<double> threshold, amount, tone, mix;
};

} // namespace ssl9000
