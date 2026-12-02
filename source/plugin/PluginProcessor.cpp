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
}

bool KeelProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void KeelProcessor::prepareToPlay (double sampleRate, int)
{
    limiter.prepare (sampleRate, getTotalNumOutputChannels(), lookaheadSeconds, maxHoldSeconds);
    setLatencySamples (limiter.getLatencySamples());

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

    PeakLimiter::Settings settings;
    settings.ceiling = juce::Decibels::decibelsToGain (static_cast<double> (ceilingParam->load()));
    settings.attackSeconds = attackParam->load() / 1000.0;
    settings.holdSeconds = holdParam->load() / 1000.0;
    settings.releaseSeconds = releaseParam->load() / 1000.0;
    limiter.setSettings (settings);

    limiter.process (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), buffer.getNumSamples());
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
