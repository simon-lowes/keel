#pragma once

#include "CodecPreview.h"
#include "LimiterChain.h"
#include "LoudnessAim.h"
#include "ListenStage.h"
#include "Macros.h"
#include "SettingsHistory.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <limits>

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
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) KEEL_NONBLOCKING override;

    /** The host stopped, or starts somewhere else: the audio still inside is dropped at the
        next block (hosts call this from any thread). Meters, and what Aim has learnt, stay. */
    void reset() override { audioResetRequested = true; }

    /** The host's bypass: the untouched input, still delayed by the reported latency
        (JUCE's default passes it early, out of step with every other track). */
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) KEEL_NONBLOCKING override;
    using AudioProcessor::processBlock;
    using AudioProcessor::processBlockBypassed;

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

    /** How large the interface is drawn (1 is 100 %); kept in the session. */
    std::atomic<float> interfaceScale { 1.0f };

    /** Undo, redo and the A and B settings (message thread). */
    SettingsHistory settingsHistory;

    /** Written into saved state; bump when the state's layout changes (parameter
        values themselves are always read by ID, so adding parameters needs no bump). */
    static constexpr int stateVersion = 1;

    /** The longest look-ahead, and the Lookahead control's default (how Keel always played). */
    static constexpr double lookaheadSeconds = 0.005;
    static constexpr double maxHoldSeconds = 0.1;

    /** Meter readings, written by the audio thread for the interface. The output
        readings are always the real master, whatever is being listened to. */
    struct Meters
    {
        std::atomic<float> momentary { -100.0f }, shortTerm { -100.0f }, integrated { -100.0f };
        std::atomic<float> loudnessRange { 0.0f }, truePeak { -100.0f }, gainReduction { 0.0f };
        std::atomic<float> inputShortTerm { -100.0f };
        std::atomic<float> matchGain { 0.0f }, previewGain { 0.0f }; // dB, what Compare and the preview apply

        /** Distortion against the input (DistortionMeter): last 400 ms and since reset, in dB,
            held within -150 (the readout's floor) and +50; NaN when there's nothing to read. */
        std::atomic<float> distortion { std::numeric_limits<float>::quiet_NaN() };
        std::atomic<float> distortionOverall { std::numeric_limits<float>::quiet_NaN() };

        /** Deepest gain reduction (dB) since the interface last took it, for the history. */
        /** Codec preview: highest true peak decoded, dBTP; NaN without a reading. */
        std::atomic<float> codecTruePeak { std::numeric_limits<float>::quiet_NaN() };
        std::atomic<float> gainReductionPeak { 0.0f };

        float takeGainReductionPeak() noexcept { return gainReductionPeak.exchange (0.0f); }
    };
    Meters meters;

    /** Aim's state for the interface: what it asks Input to be, and how it stands. */
    enum class AimState { off, measuring, settled, atLimit };
    std::atomic<float> aimGainDb { 0.0f };
    std::atomic<AimState> aimState { AimState::off };
    std::atomic<float> aimErrorLu { 0.0f };

    /** Moves Input to what Aim asks (message thread; the timer calls it 10 times a second). */
    void applyAim();

    /** Starts, changes or stops the codec preview's thread as its control says (message
        thread, from the timer; the audio thread can't). */
    void applyCodecPreview();

    /** True while Key Input is on and the host is sending a key (for the interface). */
    std::atomic<bool> keyConnected { false };

    /** Clears integrated loudness, range and peak hold (safe from any thread). */
    void resetMeters() noexcept { meterResetRequested = true; }

    /** The macros as set now. */
    MacroValues macroValues() const noexcept;

    /** The detailed settings before and after the macros (safe from any thread). */
    LimiterChain::Settings baseSettings() const noexcept;
    LimiterChain::Settings effectiveSettings() const noexcept { return macros::apply (baseSettings(), macroValues()); }

    /** Exact latency of the current settings, in samples (what the host is told). */
    int currentLatency() const noexcept { return latencyNeeded.load(); }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void timerCallback() override;

    /** Both of the host's calls: the chain runs either way, so its state, the meters and
        the latency carry straight on when bypass is switched. */
    void processAll (juce::AudioBuffer<float>&, bool bypassed) noexcept KEEL_NONBLOCKING;
    ListenStage::Settings readListenSettings (float inputGainNow) const noexcept;
    void publishMeters (float gainReduction) noexcept;

    LimiterChain limiter;
    ListenStage listen;
    CodecPreview codecPreview;
    int maxBlock = 512;
    std::atomic<int> latencyNeeded { 0 };
    std::atomic<bool> meterResetRequested { false };
    std::atomic<bool> audioResetRequested { false };
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> inputGain;

    LoudnessAim aim;
    int aimHopSamples = 4800, aimSamplesToHop = 4800;
    bool aimWasOn = false;
    std::atomic<bool> aimHasTarget { false };
    void runAim (int numSamples) noexcept;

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
    std::atomic<float>* punchDensityParam = nullptr;
    std::atomic<float>* lowEndStabilityParam = nullptr;
    std::atomic<float>* edgeParam = nullptr;
    std::atomic<float>* listenParam = nullptr;
    std::atomic<float>* previewParam = nullptr;
    std::atomic<float>* previewTargetParam = nullptr;
    std::atomic<float>* ditherParam = nullptr;
    std::atomic<float>* ditherShapingParam = nullptr;
    std::atomic<float>* ditherShapeParam = nullptr;
    std::atomic<float>* finePeaksParam = nullptr;
    std::atomic<float>* tightTruePeakParam = nullptr;
    std::atomic<float>* dcFilterParam = nullptr;
    std::atomic<float>* exactClipParam = nullptr;
    std::atomic<float>* lookaheadParam = nullptr;
    std::atomic<float>* keyInputParam = nullptr;
    std::atomic<float>* keyLowEndParam = nullptr;
    std::atomic<float>* steadyLinkParam = nullptr;
    std::atomic<float>* keyGainParam = nullptr;
    std::atomic<float>* aimParam = nullptr;
    std::atomic<float>* aimTargetParam = nullptr;
    std::atomic<float>* codecPreviewParam = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KeelProcessor)
};

} // namespace keel
