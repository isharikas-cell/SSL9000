#include <juce_audio_utils/juce_audio_utils.h>
#include "ConsoleDSP.h"

#include <memory>
#include <type_traits>
#include <cmath>

class SSL9000MasterProcessor final : public juce::AudioProcessor {
public:
    SSL9000MasterProcessor()
        : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                          .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          state(*this, nullptr, "PARAMETERS", createLayout()) {}

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout() {
        juce::AudioProcessorValueTreeState::ParameterLayout p;
        p.add(std::make_unique<juce::AudioParameterFloat>(
            "drive", "Master Harmonics", juce::NormalisableRange<float>(0.0f, 12.0f, 0.01f), 0.0f));
        p.add(std::make_unique<juce::AudioParameterFloat>(
            "width", "Stereo Width", juce::NormalisableRange<float>(0.0f, 2.0f, 0.001f), 1.0f));
        p.add(std::make_unique<juce::AudioParameterFloat>(
            "dist_threshold", "Distortion Threshold", juce::NormalisableRange<float>(-36.0f, -3.0f, 0.01f), -12.0f));
        p.add(std::make_unique<juce::AudioParameterFloat>(
            "dist_amount", "Distortion", juce::NormalisableRange<float>(0.0f, 100.0f, 0.01f), 0.0f));
        p.add(std::make_unique<juce::AudioParameterFloat>(
            "dist_tone", "Distortion Tone", juce::NormalisableRange<float>(0.0f, 100.0f, 0.01f), 50.0f));
        p.add(std::make_unique<juce::AudioParameterFloat>(
            "dist_mix", "Distortion Mix", juce::NormalisableRange<float>(0.0f, 100.0f, 0.01f), 0.0f));
        p.add(std::make_unique<juce::AudioParameterChoice>(
            "oversampling", "Oversampling", juce::StringArray { "Off", "2x", "4x" }, 1));
        return p;
    }

    const juce::String getName() const override {
#if defined(SSL9000_CS_BUILD)
        return "SSL9000 CS Master";
#else
        return "SSL9000 Master";
#endif
    }
    void prepareToPlay(double sampleRate, int maximumBlockSize) override {
        hostSampleRate = sampleRate;
        oversamplerFloat.initProcessing(static_cast<size_t>(juce::jmax(1, maximumBlockSize)));
        oversamplerDouble.initProcessing(static_cast<size_t>(juce::jmax(1, maximumBlockSize)));
        oversamplerFloat4x.initProcessing(static_cast<size_t>(juce::jmax(1, maximumBlockSize)));
        oversamplerDouble4x.initProcessing(static_cast<size_t>(juce::jmax(1, maximumBlockSize)));
        oversamplerFloat.reset(); oversamplerDouble.reset();
        oversamplerFloat4x.reset(); oversamplerDouble4x.reset();
        currentOversampling = 1;
        saturation.prepare(sampleRate * 2.0);
        distortion.prepare(sampleRate * 2.0);
        setLatencySamples(static_cast<int>(std::ceil(oversamplerFloat.getLatencyInSamples())));
    }
    void releaseResources() override {
        oversamplerFloat.reset(); oversamplerDouble.reset();
        oversamplerFloat4x.reset(); oversamplerDouble4x.reset();
    }

    bool isBusesLayoutSupported(const BusesLayout& l) const override {
        return l.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
            && l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
    }
    bool supportsDoublePrecisionProcessing() const override { return true; }

    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override {
        juce::ScopedNoDenormals noDenormals;
        processAudio(b);
    }
    void processBlock(juce::AudioBuffer<double>& b, juce::MidiBuffer&) override {
        juce::ScopedNoDenormals noDenormals;
        processAudio(b);
    }

    template <typename SampleType>
    void processAudio(juce::AudioBuffer<SampleType>& b) noexcept {
        const auto drive = static_cast<double>(state.getRawParameterValue("drive")->load());
        const auto width = static_cast<double>(state.getRawParameterValue("width")->load());
        const auto distThreshold = static_cast<double>(state.getRawParameterValue("dist_threshold")->load());
        const auto distAmount = static_cast<double>(state.getRawParameterValue("dist_amount")->load());
        const auto distTone = static_cast<double>(state.getRawParameterValue("dist_tone")->load());
        const auto distMix = static_cast<double>(state.getRawParameterValue("dist_mix")->load());
        const int mode = juce::jlimit(0, 2, static_cast<int>(state.getRawParameterValue("oversampling")->load()));
        if (mode != currentOversampling) {
            const double factor = mode == 0 ? 1.0 : (mode == 1 ? 2.0 : 4.0);
            saturation.setSampleRate(hostSampleRate * factor);
            distortion.setSampleRate(hostSampleRate * factor);
            const double latency = mode == 0 ? 0.0 : (mode == 1
                ? oversamplerFloat.getLatencyInSamples() : oversamplerFloat4x.getLatencyInSamples());
            setLatencySamples(static_cast<int>(std::ceil(latency)));
            if (mode == 1) { oversamplerFloat.reset(); oversamplerDouble.reset(); }
            if (mode == 2) { oversamplerFloat4x.reset(); oversamplerDouble4x.reset(); }
            currentOversampling = mode;
        }
        juce::dsp::AudioBlock<SampleType> block(b);
        if (mode == 0) {
            saturation.process(block, drive, width, -30.0);
            distortion.process(block, distThreshold, distAmount, distTone, distMix);
            return;
        }
        juce::dsp::AudioBlock<const SampleType> input(block);
        if constexpr (std::is_same_v<SampleType, float>) {
            if (mode == 1) {
                auto upsampled = oversamplerFloat.processSamplesUp(input);
                saturation.process(upsampled, drive, width, -30.0);
                distortion.process(upsampled, distThreshold, distAmount, distTone, distMix);
                oversamplerFloat.processSamplesDown(block);
            } else {
                auto upsampled = oversamplerFloat4x.processSamplesUp(input);
                saturation.process(upsampled, drive, width, -30.0);
                distortion.process(upsampled, distThreshold, distAmount, distTone, distMix);
                oversamplerFloat4x.processSamplesDown(block);
            }
        } else {
            if (mode == 1) {
                auto upsampled = oversamplerDouble.processSamplesUp(input);
                saturation.process(upsampled, drive, width, -30.0);
                distortion.process(upsampled, distThreshold, distAmount, distTone, distMix);
                oversamplerDouble.processSamplesDown(block);
            } else {
                auto upsampled = oversamplerDouble4x.processSamplesUp(input);
                saturation.process(upsampled, drive, width, -30.0);
                distortion.process(upsampled, distThreshold, distAmount, distTone, distMix);
                oversamplerDouble4x.processSamplesDown(block);
            }
        }
    }

    class Editor final : public juce::AudioProcessorEditor {
    private:
        class ConsoleLookAndFeel final : public juce::LookAndFeel_V4 {
        public:
            ConsoleLookAndFeel() {
                setColour(juce::Slider::textBoxTextColourId, juce::Colour(0xffe6e8e8));
                setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(0xff171b1e));
                setColour(juce::Slider::textBoxOutlineColourId, juce::Colour(0xff41494d));
                setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff171b1e));
                setColour(juce::ComboBox::textColourId, juce::Colour(0xffe6e8e8));
                setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff657078));
                setColour(juce::ComboBox::arrowColourId, juce::Colour(0xffd5b66b));
            }

            void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                  float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                                  juce::Slider&) override {
                const float diameter = juce::jmin(width - 18.0f, height - 24.0f);
                const float cx = x + width * 0.5f;
                const float cy = y + diameter * 0.5f + 5.0f;
                const float radius = diameter * 0.5f;
                const float angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);

                juce::Path track;
                track.addCentredArc(cx, cy, radius - 4.0f, radius - 4.0f, 0.0f,
                                    rotaryStartAngle, rotaryEndAngle, true);
                g.setColour(juce::Colour(0xff41494d));
                g.strokePath(track, juce::PathStrokeType(4.0f));

                juce::Path active;
                active.addCentredArc(cx, cy, radius - 4.0f, radius - 4.0f, 0.0f,
                                     rotaryStartAngle, angle, true);
                g.setColour(juce::Colour(0xffd5b66b));
                g.strokePath(active, juce::PathStrokeType(4.0f));

                const auto knobBounds = juce::Rectangle<float>(cx - radius + 9.0f, cy - radius + 9.0f,
                                                               (radius - 9.0f) * 2.0f, (radius - 9.0f) * 2.0f);
                g.setGradientFill(juce::ColourGradient(juce::Colour(0xff59636a), knobBounds.getX(),
                                                       knobBounds.getY(), juce::Colour(0xff252c31),
                                                       knobBounds.getRight(), knobBounds.getBottom(), false));
                g.fillEllipse(knobBounds);
                g.setColour(juce::Colour(0xff899399));
                g.drawEllipse(knobBounds, 1.0f);

                juce::Path pointer;
                pointer.startNewSubPath(cx, cy - radius + 14.0f);
                pointer.lineTo(cx, cy - radius + 25.0f);
                pointer.applyTransform(juce::AffineTransform::rotation(angle, cx, cy));
                g.setColour(juce::Colour(0xffffe6a3));
                g.strokePath(pointer, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved,
                                                           juce::PathStrokeType::rounded));
                g.setColour(juce::Colour(0xff171b1e));
                g.fillEllipse(cx - 3.0f, cy - 3.0f, 6.0f, 6.0f);
            }
        };

    public:
        explicit Editor(SSL9000MasterProcessor& p)
            : AudioProcessorEditor(p), processor(p) {
            setLookAndFeel(&consoleLookAndFeel);
            setSize(920, 500);

            addControl(drive, driveAttachment, driveLabel, "HARMONICS", "drive");
            addControl(width, widthAttachment, widthLabel, "STEREO WIDTH", "width");
            addControl(distThreshold, distThresholdAttachment, distThresholdLabel, "THRESHOLD", "dist_threshold");
            addControl(distAmount, distAmountAttachment, distAmountLabel, "OVERDRIVE", "dist_amount");
            addControl(distTone, distToneAttachment, distToneLabel, "TONE", "dist_tone");
            addControl(distMix, distMixAttachment, distMixLabel, "MIX", "dist_mix");

            oversampling.addItemList({ "OFF", "2X", "4X" }, 1);
            oversampling.setSelectedId(2, juce::dontSendNotification);
            oversampling.setJustificationType(juce::Justification::centred);
            addAndMakeVisible(oversampling);
            oversamplingAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
                processor.state, "oversampling", oversampling);
        }

        ~Editor() override {
            setLookAndFeel(nullptr);
        }

        void paint(juce::Graphics& g) override {
            g.fillAll(juce::Colour(0xff171b1e));

            g.setGradientFill(juce::ColourGradient(juce::Colour(0xff343d43), 0.0f, 0.0f,
                                                   juce::Colour(0xff22292e), 0.0f, 88.0f, false));
            g.fillRect(0, 0, getWidth(), 88);

            g.setColour(juce::Colour(0xffd5b66b));
            g.fillRect(20, 18, 4, 48);
            g.setColour(juce::Colour(0xfff0f1ed));
            g.setFont(juce::Font(25.0f, juce::Font::bold));
            #if defined(SSL9000_CS_BUILD)
            g.drawText("SSL9000 CS MASTER", 38, 17, 430, 30, juce::Justification::centredLeft);
#else
            g.drawText("SSL9000 MASTER", 38, 17, 430, 30, juce::Justification::centredLeft);
#endif
            g.setColour(juce::Colour(0xffaeb8bb));
            g.setFont(juce::Font(10.5f, juce::Font::bold));
            g.drawText("SOLID STATE LOGIC  |  9000 SERIES", 40, 50, 430, 16, juce::Justification::centredLeft);
            g.setColour(juce::Colour(0xffd5b66b));
            g.drawText("STEREO", getWidth() - 115, 24, 78, 20, juce::Justification::centredRight);
            g.setColour(juce::Colour(0xff7f8a90));
            g.setFont(juce::Font(9.5f));
            g.drawText("STEREO BUS PROCESSING  |  ANALOG-INSPIRED SIGNAL PATH", 22, 94, getWidth() - 44, 18, juce::Justification::centredLeft);

            auto drawPanel = [&g](juce::Rectangle<int> r, const juce::String& heading, juce::Colour accent) {
                g.setColour(juce::Colour(0xff242b30));
                g.fillRoundedRectangle(r.toFloat(), 7.0f);
                g.setColour(juce::Colour(0xff485258));
                g.drawRoundedRectangle(r.toFloat(), 7.0f, 1.0f);
                g.setColour(accent);
                g.fillRect(r.getX() + 1, r.getY() + 1, r.getWidth() - 2, 3);
                g.setColour(juce::Colour(0xffd9dedf));
                g.setFont(juce::Font(11.0f, juce::Font::bold));
                g.drawText(heading, r.getX() + 14, r.getY() + 12, r.getWidth() - 28, 20,
                           juce::Justification::centredLeft);
                g.setColour(juce::Colour(0xff465158));
                g.drawHorizontalLine(r.getY() + 39, static_cast<float>(r.getX() + 12),
                                     static_cast<float>(r.getRight() - 12));
            };

            drawPanel({ 20, 120, 276, 300 }, "INPUT / WIDTH", juce::Colour(0xffd5b66b));
            drawPanel({ 310, 120, 590, 300 }, "OVERDRIVE", juce::Colour(0xff6fa7a1));

            g.setColour(juce::Colour(0xff7f8a90));
            g.setFont(juce::Font(9.0f));
            g.drawText("OVERSAMPLING", 22, 442, 120, 16, juce::Justification::centredLeft);
            g.drawText("INTERNAL DSP  |  DOUBLE PRECISION", 560, 455, 338, 16,
                       juce::Justification::centredRight);
            g.setColour(juce::Colour(0xff394248));
            g.drawHorizontalLine(435, 20.0f, static_cast<float>(getWidth() - 20));
        }

        void resized() override {
            driveLabel.setBounds(39, 174, 108, 18);
            drive.setBounds(34, 196, 118, 150);
            widthLabel.setBounds(169, 174, 108, 18);
            width.setBounds(164, 196, 118, 150);

            distThresholdLabel.setBounds(328, 174, 118, 18);
            distThreshold.setBounds(324, 196, 122, 150);
            distAmountLabel.setBounds(468, 174, 118, 18);
            distAmount.setBounds(464, 196, 122, 150);
            distToneLabel.setBounds(608, 174, 118, 18);
            distTone.setBounds(604, 196, 122, 150);
            distMixLabel.setBounds(748, 174, 118, 18);
            distMix.setBounds(744, 196, 122, 150);

            oversampling.setBounds(150, 440, 100, 26);
        }

    private:
        void addControl(juce::Slider& slider,
                        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>& attachment,
                        juce::Label& label, const juce::String& labelText, const juce::String& parameterId) {
            label.setText(labelText, juce::dontSendNotification);
            label.setJustificationType(juce::Justification::centred);
            label.setFont(juce::Font(10.0f, juce::Font::bold));
            label.setColour(juce::Label::textColourId, juce::Colour(0xffc7d0d1));
            addAndMakeVisible(label);

            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setRotaryParameters(juce::MathConstants<float>::pi * 1.2f,
                                       juce::MathConstants<float>::pi * 2.8f, true);
            slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 76, 19);
            slider.setNumDecimalPlacesToDisplay(1);
            addAndMakeVisible(slider);
            attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
                processor.state, parameterId, slider);
        }

        SSL9000MasterProcessor& processor;
        ConsoleLookAndFeel consoleLookAndFeel;
        juce::Slider drive, width, distThreshold, distAmount, distTone, distMix;
        juce::Label driveLabel, widthLabel, distThresholdLabel, distAmountLabel, distToneLabel, distMixLabel;
        juce::ComboBox oversampling;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>
            driveAttachment, widthAttachment, distThresholdAttachment, distAmountAttachment,
            distToneAttachment, distMixAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> oversamplingAttachment;
    };

    juce::AudioProcessorEditor* createEditor() override { return new Editor(*this); }
    bool hasEditor() const override { return true; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& d) override {
        auto tree = state.copyState();
        std::unique_ptr<juce::XmlElement> xml(tree.createXml());
        copyXmlToBinary(*xml, d);
    }
    void setStateInformation(const void* d, int n) override {
        std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(d, n));
        if (xml && xml->hasTagName(state.state.getType()))
            state.replaceState(juce::ValueTree::fromXml(*xml));
    }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }

    // Preallocated FIR pipelines for Off, 2x and 4x modes.
    juce::dsp::Oversampling<float> oversamplerFloat { 2, 1, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true };
    juce::dsp::Oversampling<double> oversamplerDouble { 2, 1, juce::dsp::Oversampling<double>::filterHalfBandFIREquiripple, true, true };
    juce::dsp::Oversampling<float> oversamplerFloat4x { 2, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true };
    juce::dsp::Oversampling<double> oversamplerDouble4x { 2, 2, juce::dsp::Oversampling<double>::filterHalfBandFIREquiripple, true, true };
    double hostSampleRate = 44100.0;
    int currentOversampling = 1;
    ssl9000::DynamicSaturation saturation;
    ssl9000::SD1Overdrive distortion;
    juce::AudioProcessorValueTreeState state;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SSL9000MasterProcessor(); }
