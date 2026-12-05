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
            // Saturate the original stereo channels first. Apply width afterwards
            // in the linear M/S domain so changing Side gain cannot modulate or
            // distort the Mid (phantom-centre) signal.
            const double shapedL = std::tanh(inL * curve) / curve;
            const double shapedR = std::tanh(inR * curve) / curve;
            const double saturatedL = inL + saturation * (shapedL - inL);
            const double saturatedR = inR + saturation * (shapedR - inR);

            const double mid = 0.5 * (saturatedL + saturatedR);
            const double side = 0.5 * (saturatedL - saturatedR) * sideGain;
            left[i] = static_cast<SampleType>(mid + side);
            right[i] = static_cast<SampleType>(mid - side);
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


 
// SD-1-inspired asymmetrical soft-overdrive stage.
// Uses a smooth, asymmetric transfer curve and a non-cutting high-shelf tone control.
// DSP state and intermediate calculations use double precision.
class SD1Overdrive {
public:
    void prepare(double newSampleRate) noexcept {
        setSampleRate(newSampleRate);
        threshold.setCurrentAndTargetValue(std::pow(10.0, -12.0 / 20.0));
        amount.setCurrentAndTargetValue(0.0);
        tone.setCurrentAndTargetValue(0.5);
        mix.setCurrentAndTargetValue(0.0);
        lowState[0] = lowState[1] = 0.0;
        resetHighCutState();
    }

    void setSampleRate(double newSampleRate) noexcept {
        sampleRate = newSampleRate > 1.0 ? newSampleRate : 44100.0;
        updateHighCutCoefficients();
        resetHighCutState();
        // Shelf pivot only; the dedicated output low-pass below defines the
        // 20 kHz upper bandwidth of this overdrive stage.
        toneLowpassCoeff = std::exp(-2.0 * juce::MathConstants<double>::pi * 500.0 / sampleRate);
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
            const double inputL = static_cast<double>(left[i]);
            const double inputR = static_cast<double>(right[i]);

            // A fully dry setting is a true bypass: preserve every sample bit-for-bit.
            if (wetMix <= 1.0e-6) {
                left[i] = static_cast<SampleType>(inputL);
                right[i] = static_cast<SampleType>(inputR);
                resetHighCutState();
                continue;
            }

            const double drive = 1.0 + amountValue * 18.0;
            const double lowGain = 1.0 - 0.65 * tonePosition;
            const double drivenL = amountValue <= 1.0e-6 ? inputL
                : softClip(inputL, thresholdLevel, drive, 1.0);
            const double drivenR = amountValue <= 1.0e-6 ? inputR
                : softClip(inputR, thresholdLevel, drive, 0.78);

            lowState[0] = toneLowpassCoeff * lowState[0] + (1.0 - toneLowpassCoeff) * drivenL;
            lowState[1] = toneLowpassCoeff * lowState[1] + (1.0 - toneLowpassCoeff) * drivenR;
            // Broad low shelf: reduce low-frequency content as Tone increases.
            // The 500 Hz pivot keeps the 20 kHz band effectively at unity gain.
            const double tonedL = drivenL + (lowGain - 1.0) * lowState[0];
            const double tonedR = drivenR + (lowGain - 1.0) * lowState[1];

            // A soft knee catches rare shelf-related overshoots without the
            // derivative discontinuity (and crackle) of a hard sample clamp.
            const double outputL = smoothLimit(inputL + wetMix * (tonedL - inputL));
            const double outputR = smoothLimit(inputR + wetMix * (tonedR - inputR));
            // Apply the 20 kHz bandwidth limit after wet/dry blending so no
            // signal above the specified cutoff can leave this overdrive stage.
            left[i] = static_cast<SampleType>(processHighCut(outputL, 0));
            right[i] = static_cast<SampleType>(processHighCut(outputR, 1));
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
    struct BiquadCoefficients {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0;
        double a1 = 0.0, a2 = 0.0;
    };

    struct BiquadState {
        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
    };

    void updateHighCutCoefficients() noexcept {
        // Four Butterworth sections form a steep eighth-order low-pass.
        // Keep the passband edge at 20 kHz whenever the host rate can represent it.
        const double cutoff = juce::jmin(20000.0, sampleRate * 0.49);
        const double omega = 2.0 * juce::MathConstants<double>::pi * cutoff / sampleRate;
        const double cosine = std::cos(omega);
        const double sine = std::sin(omega);
        constexpr double qValues[4] {
            0.509795579104159, 0.601344886935045,
            0.899976223136416, 2.562915447741506
        };
        for (int section = 0; section < 4; ++section) {
            const double alpha = sine / (2.0 * qValues[section]);
            const double a0 = 1.0 + alpha;
            highCut[section].b0 = ((1.0 - cosine) * 0.5) / a0;
            highCut[section].b1 = (1.0 - cosine) / a0;
            highCut[section].b2 = highCut[section].b0;
            highCut[section].a1 = (-2.0 * cosine) / a0;
            highCut[section].a2 = (1.0 - alpha) / a0;
        }
    }

    void resetHighCutState() noexcept {
        for (auto& channel : highCutState)
            for (auto& section : channel)
                section = {};
    }

    double processHighCut(double input, int channel) noexcept {
        double output = input;
        for (int section = 0; section < 4; ++section) {
            auto& state = highCutState[channel][section];
            const auto& coeff = highCut[section];
            const double filtered = coeff.b0 * output
                + coeff.b1 * state.x1 + coeff.b2 * state.x2
                - coeff.a1 * state.y1 - coeff.a2 * state.y2;
            state.x2 = state.x1;
            state.x1 = output;
            state.y2 = state.y1;
            state.y1 = filtered;
            output = filtered;
        }
        return output;
    }

    static double smoothLimit(double input) noexcept {
        constexpr double kneeStart = 0.98;
        constexpr double remainingHeadroom = 1.0 - kneeStart;
        const double magnitude = std::abs(input);
        if (magnitude <= kneeStart)
            return input;

        const double limited = kneeStart + remainingHeadroom
            * std::tanh((magnitude - kneeStart) / remainingHeadroom);
        return std::copysign(limited, input);
    }

    static double softClip(double input, double thresholdLevel,
                           double drive, double asymmetry) noexcept {
        const double magnitude = std::abs(input);
        if (magnitude <= thresholdLevel)
            return input;

        const double headroom = juce::jmax(1.0e-6, 1.0 - thresholdLevel);
        const double curveDrive = juce::jmax(1.0, drive * asymmetry);
        // Use an excess-level tanh with unity slope at the threshold.
        // This keeps both value and first derivative continuous as the
        // waveform crosses the onset of distortion (avoids transient ticks).
        const double over = (magnitude - thresholdLevel) / headroom;
        const double shaped = thresholdLevel
            + headroom * std::tanh(curveDrive * over) / curveDrive;
        return std::copysign(shaped, input);
    }

    double sampleRate = 44100.0;
    double toneLowpassCoeff = 0.0;
    double lowState[2] { 0.0, 0.0 };
    BiquadCoefficients highCut[4];
    BiquadState highCutState[2][4];
    juce::SmoothedValue<double> threshold, amount, tone, mix;
};

} // namespace ssl9000
