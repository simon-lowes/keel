#pragma once

#include "LimiterChain.h"
#include "LoudnessMeter.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace keel
{

class KeelProcessor final : public juce::AudioProcessor,
                            private juce::Timer
{
public:
    KeelProcessor();
    ~KeelProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Keel"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState parameters;

    /** Fixed look-ahead, so latency never changes while playing. */
    static constexpr double lookaheadSeconds = 0.005;
    static constexpr double maxHoldSeconds = 0.1;

    /** Output meter readings, written by the audio thread for the interface. */
    struct Meters
    {
        std::atomic<float> momentary { -100.0f }, shortTerm { -100.0f }, integrated { -100.0f };
        std::atomic<float> loudnessRange { 0.0f }, truePeak { -100.0f }, gainReduction { 0.0f };
    };
    Meters meters;

    /** Clears integrated loudness, range and peak hold (safe from any thread). */
    void resetMeters() noexcept { meterResetRequested = true; }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    LimiterChain::Settings readSettings() const noexcept;
    void timerCallback() override;

    LimiterChain limiter;
    LoudnessMeter outputMeter;
    std::atomic<int> latencyNeeded { 0 };
    std::atomic<bool> meterResetRequested { false };
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> inputGain;

    std::atomic<float>* inputParam = nullptr;
    std::atomic<float>* ceilingParam = nullptr;
    std::atomic<float>* attackParam = nullptr;
    std::atomic<float>* holdParam = nullptr;
    std::atomic<float>* releaseParam = nullptr;
    std::atomic<float>* oversamplingParam = nullptr;
    std::atomic<float>* truePeakParam = nullptr;
    std::atomic<float>* truePeakGridParam = nullptr;
    std::atomic<float>* lowEndHoldParam = nullptr;
    std::atomic<float>* releaseAdaptParam = nullptr;
    std::atomic<float>* rideParam = nullptr;
    std::atomic<float>* stereoLinkParam = nullptr;
    std::atomic<float>* lowBandLinkParam = nullptr;
    std::atomic<float>* lowWeightParam = nullptr;
    std::atomic<float>* midWeightParam = nullptr;
    std::atomic<float>* highWeightParam = nullptr;
    std::atomic<float>* msLinkParam = nullptr;
    std::atomic<float>* clipBalanceParam = nullptr;
    std::atomic<float>* clipKneeParam = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KeelProcessor)
};

} // namespace keel
