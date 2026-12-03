#include "PluginProcessor.h"

namespace keel
{

namespace
{
    // Parameter IDs are saved in sessions: never rename one.
    const juce::ParameterID inputId { "input", 1 };
    const juce::ParameterID ceilingId { "ceiling", 1 };
    const juce::ParameterID attackId { "attack", 1 };
    const juce::ParameterID holdId { "hold", 1 };
    const juce::ParameterID releaseId { "release", 1 };
    const juce::ParameterID oversamplingId { "oversampling", 1 };
    const juce::ParameterID truePeakId { "truePeak", 1 };
    const juce::ParameterID truePeakGridId { "truePeakGrid", 1 };
    const juce::ParameterID lowEndHoldId { "lowEndHold", 1 };
    const juce::ParameterID releaseAdaptId { "releaseAdapt", 1 };
    const juce::ParameterID rideId { "ride", 1 };
    const juce::ParameterID stereoLinkId { "stereoLink", 1 };
    const juce::ParameterID lowBandLinkId { "lowBandLink", 1 };
    const juce::ParameterID lowWeightId { "lowWeight", 1 };
    const juce::ParameterID midWeightId { "midWeight", 1 };
    const juce::ParameterID highWeightId { "highWeight", 1 };
    const juce::ParameterID msLinkId { "msLink", 1 };
    const juce::ParameterID clipBalanceId { "clipBalance", 1 };
    const juce::ParameterID clipKneeId { "clipKnee", 1 };

    // Choice indices are saved in sessions: only ever append.
    constexpr int oversamplingFactors[] = { 1, 2, 4, 8, 16 };
    constexpr int truePeakGrids[] = { 4, 8, 16 };

    float toDisplay (double value, float floor) noexcept
    {
        return std::isfinite (value) ? static_cast<float> (value) : floor;
    }

    juce::NormalisableRange<float> skewedRange (float min, float max, float centre)
    {
        juce::NormalisableRange<float> range { min, max };
        range.setSkewForCentre (centre);
        return range;
    }
}

juce::AudioProcessorValueTreeState::ParameterLayout KeelProcessor::createLayout()
{
    using Float = juce::AudioParameterFloat;
    using Attributes = juce::AudioParameterFloatAttributes;

    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<Float> (inputId, "Input", juce::NormalisableRange<float> { 0.0f, 24.0f, 0.01f }, 0.0f,
                                         Attributes().withLabel ("dB")));
    layout.add (std::make_unique<Float> (ceilingId, "Ceiling", juce::NormalisableRange<float> { -12.0f, 0.0f, 0.01f }, -1.0f,
                                         Attributes().withLabel ("dB")));
    layout.add (std::make_unique<Float> (attackId, "Attack", skewedRange (0.05f, 5.0f, 1.0f), 1.5f,
                                         Attributes().withLabel ("ms")));
    layout.add (std::make_unique<Float> (holdId, "Hold", skewedRange (0.0f, 100.0f, 10.0f), 0.0f,
                                         Attributes().withLabel ("ms")));
    layout.add (std::make_unique<Float> (releaseId, "Release", skewedRange (1.0f, 1000.0f, 80.0f), 50.0f,
                                         Attributes().withLabel ("ms")));
    layout.add (std::make_unique<juce::AudioParameterChoice> (oversamplingId, "Oversampling",
                                                              juce::StringArray { "Off", "2x", "4x", "8x", "16x" }, 2));
    layout.add (std::make_unique<juce::AudioParameterBool> (truePeakId, "True Peak", true));
    layout.add (std::make_unique<juce::AudioParameterChoice> (truePeakGridId, "True Peak Detection",
                                                              juce::StringArray { "4x + margin", "8x", "16x" }, 1));
    // Hold the gain flat across this much of a bass cycle while bass dominates.
    layout.add (std::make_unique<Float> (lowEndHoldId, "Low-end Hold", juce::NormalisableRange<float> { 0.0f, 100.0f, 1.0f }, 100.0f,
                                         Attributes().withLabel ("%")));
    // How much long, deep limiting slows the release (0: fixed release).
    layout.add (std::make_unique<Float> (releaseAdaptId, "Release Adapt", juce::NormalisableRange<float> { 0.0f, 100.0f, 1.0f }, 50.0f,
                                         Attributes().withLabel ("%")));
    // Share of the work a slow, gentle gain ride takes before the peak stage.
    layout.add (std::make_unique<Float> (rideId, "Ride", juce::NormalisableRange<float> { 0.0f, 100.0f, 1.0f }, 0.0f,
                                         Attributes().withLabel ("%")));

    // M4. Defaults reproduce the earlier behaviour exactly (fully linked, neutral detection).
    // How much the channels share one gain; below 100% each limits more on its own.
    layout.add (std::make_unique<Float> (stereoLinkId, "Stereo Link", juce::NormalisableRange<float> { 0.0f, 100.0f, 1.0f }, 100.0f,
                                         Attributes().withLabel ("%")));
    // How far bass pulls the stereo link back towards 100%, keeping the low end centred.
    layout.add (std::make_unique<Float> (lowBandLinkId, "Low-band Link", juce::NormalisableRange<float> { 0.0f, 100.0f, 1.0f }, 100.0f,
                                         Attributes().withLabel ("%")));
    // How strongly each region drives the ride (detection only; the gain stays wideband).
    const juce::NormalisableRange<float> weightRange { -12.0f, 12.0f, 0.1f };
    layout.add (std::make_unique<Float> (lowWeightId, "Low Detection", weightRange, 0.0f, Attributes().withLabel ("dB")));
    layout.add (std::make_unique<Float> (midWeightId, "Mid Detection", weightRange, 0.0f, Attributes().withLabel ("dB")));
    layout.add (std::make_unique<Float> (highWeightId, "High Detection", weightRange, 0.0f, Attributes().withLabel ("dB")));
    // How much the side signal counts in the ride's detection.
    layout.add (std::make_unique<Float> (msLinkId, "M/S Link", juce::NormalisableRange<float> { 0.0f, 100.0f, 1.0f }, 100.0f,
                                         Attributes().withLabel ("%")));

    // M5. Default 0% is off, so the earlier sound is unchanged.
    // How much of the peak reduction an anti-aliased clipper takes before the limiter:
    // 0% none, 100% all of it (the limiter only tidies up).
    layout.add (std::make_unique<Float> (clipBalanceId, "Clip Balance", juce::NormalisableRange<float> { 0.0f, 100.0f, 1.0f }, 0.0f,
                                         Attributes().withLabel ("%")));
    // How gently the clipper bends into its threshold: 0% hard, 100% softest.
    layout.add (std::make_unique<Float> (clipKneeId, "Clip Knee", juce::NormalisableRange<float> { 0.0f, 100.0f, 1.0f }, 30.0f,
                                         Attributes().withLabel ("%")));
    return layout;
}

KeelProcessor::KeelProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      parameters (*this, nullptr, "Keel", createLayout())
{
    inputParam = parameters.getRawParameterValue (inputId.getParamID());
    ceilingParam = parameters.getRawParameterValue (ceilingId.getParamID());
    attackParam = parameters.getRawParameterValue (attackId.getParamID());
    holdParam = parameters.getRawParameterValue (holdId.getParamID());
    releaseParam = parameters.getRawParameterValue (releaseId.getParamID());
    oversamplingParam = parameters.getRawParameterValue (oversamplingId.getParamID());
    truePeakParam = parameters.getRawParameterValue (truePeakId.getParamID());
    truePeakGridParam = parameters.getRawParameterValue (truePeakGridId.getParamID());
    lowEndHoldParam = parameters.getRawParameterValue (lowEndHoldId.getParamID());
    releaseAdaptParam = parameters.getRawParameterValue (releaseAdaptId.getParamID());
    rideParam = parameters.getRawParameterValue (rideId.getParamID());
    stereoLinkParam = parameters.getRawParameterValue (stereoLinkId.getParamID());
    lowBandLinkParam = parameters.getRawParameterValue (lowBandLinkId.getParamID());
    lowWeightParam = parameters.getRawParameterValue (lowWeightId.getParamID());
    midWeightParam = parameters.getRawParameterValue (midWeightId.getParamID());
    highWeightParam = parameters.getRawParameterValue (highWeightId.getParamID());
    msLinkParam = parameters.getRawParameterValue (msLinkId.getParamID());
    clipBalanceParam = parameters.getRawParameterValue (clipBalanceId.getParamID());
    clipKneeParam = parameters.getRawParameterValue (clipKneeId.getParamID());

    // Latency changes (oversampling, true peak) are reported from the message thread.
    startTimerHz (10);
}

KeelProcessor::~KeelProcessor()
{
    stopTimer();
}

LimiterChain::Settings KeelProcessor::readSettings() const noexcept
{
    LimiterChain::Settings settings;
    settings.ceiling = juce::Decibels::decibelsToGain (static_cast<double> (ceilingParam->load()));
    settings.attackSeconds = attackParam->load() / 1000.0;
    settings.holdSeconds = holdParam->load() / 1000.0;
    settings.releaseSeconds = releaseParam->load() / 1000.0;
    settings.oversampling = oversamplingFactors[juce::jlimit (0, 4, juce::roundToInt (oversamplingParam->load()))];
    settings.truePeak = truePeakParam->load() > 0.5f;
    settings.truePeakFactor = truePeakGrids[juce::jlimit (0, 2, juce::roundToInt (truePeakGridParam->load()))];
    settings.lowEndHold = lowEndHoldParam->load() / 100.0;
    settings.releaseAdaptivity = releaseAdaptParam->load() / 100.0;
    settings.ride = rideParam->load() / 100.0;
    settings.stereoLink = stereoLinkParam->load() / 100.0;
    settings.lowBandLink = lowBandLinkParam->load() / 100.0;
    settings.lowWeight = juce::Decibels::decibelsToGain (static_cast<double> (lowWeightParam->load()), -1000.0);
    settings.midWeight = juce::Decibels::decibelsToGain (static_cast<double> (midWeightParam->load()), -1000.0);
    settings.highWeight = juce::Decibels::decibelsToGain (static_cast<double> (highWeightParam->load()), -1000.0);
    settings.msLink = msLinkParam->load() / 100.0;
    settings.clipBalance = clipBalanceParam->load() / 100.0;
    settings.clipKnee = clipKneeParam->load() / 100.0;
    return settings;
}

void KeelProcessor::timerCallback()
{
    const int needed = latencyNeeded.load();
    if (needed != getLatencySamples())
        setLatencySamples (needed);
}

bool KeelProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void KeelProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    limiter.prepare (sampleRate, getTotalNumOutputChannels(), juce::jmax (samplesPerBlock, 32), lookaheadSeconds, maxHoldSeconds);
    limiter.setSettings (readSettings());
    latencyNeeded = limiter.getLatencySamples();
    setLatencySamples (latencyNeeded.load());

    outputMeter.prepare (sampleRate, getTotalNumOutputChannels());

    inputGain.reset (sampleRate, 0.02);
    inputGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (inputParam->load()));
}

void KeelProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, buffer.getNumSamples());

    inputGain.setTargetValue (juce::Decibels::decibelsToGain (inputParam->load()));
    if (inputGain.isSmoothing())
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const float g = inputGain.getNextValue();
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                buffer.getWritePointer (ch)[i] *= g;
        }
    else
        buffer.applyGain (inputGain.getTargetValue());

    // Changing oversampling or true peak allocates nothing; the new latency is
    // reported to the host from the timer.
    limiter.setSettings (readSettings());
    latencyNeeded = limiter.getLatencySamples();

    limiter.process (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), buffer.getNumSamples());

    if (meterResetRequested.exchange (false))
        outputMeter.resetIntegrated();
    outputMeter.process (buffer.getArrayOfReadPointers(), buffer.getNumChannels(), buffer.getNumSamples());

    constexpr float floor = -100.0f;
    meters.momentary = toDisplay (outputMeter.getMomentary(), floor);
    meters.shortTerm = toDisplay (outputMeter.getShortTerm(), floor);
    meters.integrated = toDisplay (outputMeter.getIntegrated(), floor);
    meters.loudnessRange = static_cast<float> (outputMeter.getLoudnessRange());
    meters.truePeak = toDisplay (outputMeter.getTruePeakDb(), floor);
    meters.gainReduction = -juce::Decibels::gainToDecibels (limiter.getCurrentGain(), floor);
}

juce::AudioProcessorEditor* KeelProcessor::createEditor()
{
    // A plain editor until the real interface (milestone M6).
    return new juce::GenericAudioProcessorEditor (*this);
}

void KeelProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = parameters.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void KeelProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (parameters.state.getType()))
            parameters.replaceState (juce::ValueTree::fromXml (*xml));
}

} // namespace keel

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new keel::KeelProcessor();
}
