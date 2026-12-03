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
            "drive", "Master Saturation", juce::NormalisableRange<float>(0.0f, 12.0f, 0.01f), 0.0f));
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

    const juce::String getName() const override { return "SSL9000 Master"; }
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
    public:
        explicit Editor(SSL9000MasterProcessor& p) : AudioProcessorEditor(p), processor(p) {
            setSize(620, 350);
            title.setText("SSL9000 Master", juce::dontSendNotification);
            title.setFont(juce::Font(22.0f, juce::Font::bold));
            addAndMakeVisible(title);
            addControl(drive, driveAttachment, driveLabel, "Saturation", "drive");
            addControl(width, widthAttachment, widthLabel, "Stereo Width", "width");
            addControl(distThreshold, distThresholdAttachment, distThresholdLabel, "Threshold", "dist_threshold");
            addControl(distAmount, distAmountAttachment, distAmountLabel, "Distortion", "dist_amount");
            addControl(distTone, distToneAttachment, distToneLabel, "Tone", "dist_tone");
            addControl(distMix, distMixAttachment, distMixLabel, "Mix", "dist_mix");
            oversampling.addItemList({ "Off", "2x", "4x" }, 1);
            oversampling.setSelectedId(2, juce::dontSendNotification);
            addAndMakeVisible(oversampling);
            oversamplingAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
                processor.state, "oversampling", oversampling);
        }
        void paint(juce::Graphics& g) override {
            g.fillAll(juce::Colour(0xff20242a));
            g.setColour(juce::Colours::lightgrey);
            g.drawText("Stereo master processing • double-precision DSP",
                       20, 328, getWidth() - 40, 16, juce::Justification::centredLeft);
        }
        void resized() override {
            title.setBounds(20, 10, 580, 30);
            const int xs[] { 35, 255, 475 };
            const int ys[] { 52, 174 };
            juce::Component* controls[] { &drive, &width, &distThreshold, &distAmount, &distTone, &distMix };
            juce::Label* labels[] { &driveLabel, &widthLabel, &distThresholdLabel, &distAmountLabel, &distToneLabel, &distMixLabel };
            for (int i = 0; i < 6; ++i) {
                const int x = xs[i % 3], y = ys[i / 3];
                labels[i]->setBounds(x, y, 110, 18);
                controls[i]->setBounds(x, y + 18, 110, 94);
            }
            oversampling.setBounds(255, 302, 110, 24);
        }
    private:
        void addControl(juce::Slider& s,
                        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>& a,
                        juce::Label& label, const juce::String& labelText, const juce::String& id) {
            label.setText(labelText, juce::dontSendNotification);
            label.setJustificationType(juce::Justification::centred);
            addAndMakeVisible(label);
            s.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            s.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 76, 18);
            addAndMakeVisible(s);
            a = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(processor.state, id, s);
        }
        SSL9000MasterProcessor& processor;
        juce::Label title;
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
    ssl9000::DS1Distortion distortion;
    juce::AudioProcessorValueTreeState state;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SSL9000MasterProcessor(); }
