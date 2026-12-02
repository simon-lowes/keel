#pragma once

#include "PeakLimiter.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace keel
{

class KeelProcessor final : public juce::AudioProcessor
{
public:
    KeelProcessor();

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

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    PeakLimiter limiter;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> inputGain;

    std::atomic<float>* inputParam = nullptr;
    std::atomic<float>* ceilingParam = nullptr;
    std::atomic<float>* attackParam = nullptr;
    std::atomic<float>* holdParam = nullptr;
    std::atomic<float>* releaseParam = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KeelProcessor)
};

} // namespace keel
