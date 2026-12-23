#include "PluginProcessor.h"

#include "DeliverySpec.h"
#include "EditorWindow.h"
#include "Parameters.h"

namespace keel
{

namespace
{
    // Parameter IDs live in Parameters.h.
    const juce::Identifier interfaceScaleProperty { "interfaceScale" };
    const juce::ParameterID inputId { ids::input, 1 };
    const juce::ParameterID ceilingId { ids::ceiling, 1 };
    const juce::ParameterID attackId { ids::attack, 1 };
    const juce::ParameterID lookaheadId { ids::lookahead, 1 };
    const juce::ParameterID holdId { ids::hold, 1 };
    const juce::ParameterID releaseId { ids::release, 1 };
    const juce::ParameterID oversamplingId { ids::oversampling, 1 };
    const juce::ParameterID truePeakId { ids::truePeak, 1 };
    const juce::ParameterID truePeakGridId { ids::truePeakGrid, 1 };
    const juce::ParameterID lowEndHoldId { ids::lowEndHold, 1 };
    const juce::ParameterID releaseAdaptId { ids::releaseAdapt, 1 };
    const juce::ParameterID rideId { ids::ride, 1 };
    const juce::ParameterID stereoLinkId { ids::stereoLink, 1 };
    const juce::ParameterID lowBandLinkId { ids::lowBandLink, 1 };
    const juce::ParameterID lowWeightId { ids::lowWeight, 1 };
    const juce::ParameterID midWeightId { ids::midWeight, 1 };
    const juce::ParameterID highWeightId { ids::highWeight, 1 };
    const juce::ParameterID msLinkId { ids::msLink, 1 };
    const juce::ParameterID clipBalanceId { ids::clipBalance, 1 };
    const juce::ParameterID clipKneeId { ids::clipKnee, 1 };
    const juce::ParameterID punchDensityId { ids::punchDensity, 1 };
    const juce::ParameterID lowEndStabilityId { ids::lowEndStability, 1 };
    const juce::ParameterID edgeId { ids::edge, 1 };
    const juce::ParameterID listenId { ids::listen, 1 };
    const juce::ParameterID previewId { ids::preview, 1 };
    const juce::ParameterID previewTargetId { ids::previewTarget, 1 };
    const juce::ParameterID ditherId { ids::dither, 1 };
    const juce::ParameterID ditherShapingId { ids::ditherShaping, 1 };
    const juce::ParameterID ditherShapeId { ids::ditherShape, 1 };
    const juce::ParameterID finePeaksId { ids::finePeaks, 1 };
    const juce::ParameterID tightTruePeakId { ids::tightTruePeak, 1 };
    const juce::ParameterID deliveryCheckId { ids::deliveryCheck, 1 };
    const juce::ParameterID dcFilterId { ids::dcFilter, 1 };
    const juce::ParameterID exactClipId { ids::exactClip, 1 };
    const juce::ParameterID deliveryTargetId { ids::deliveryTarget, 1 };
    const juce::ParameterID deliveryToleranceId { ids::deliveryTolerance, 1 };
    const juce::ParameterID deliveryPeakId { ids::deliveryPeak, 1 };
    const juce::ParameterID keyInputId { ids::keyInput, 1 };
    const juce::ParameterID keyGainId { ids::keyGain, 1 };
    const juce::ParameterID keyLowEndId { ids::keyLowEnd, 1 };
    const juce::ParameterID steadyLinkId { ids::steadyLink, 1 };
    const juce::ParameterID aimId { ids::aim, 1 };
    const juce::ParameterID aimTargetId { ids::aimTarget, 1 };
    const juce::ParameterID codecPreviewId { ids::codecPreview, 1 };

    constexpr float inputLowestDb = 0.0f, inputHighestDb = 24.0f;

    // Choice indices are saved in sessions: only ever append.
    constexpr int oversamplingFactors[] = { 1, 2, 4, 8, 16, 32 };
    constexpr int truePeakGrids[] = { 4, 8, 16 };
    constexpr int ditherWordLengths[] = { 0, 24, 20, 16 };
    constexpr double previewTargets[] = { -14.0, -14.0, -16.0 }; // Off, -14, -16; Custom reads its own control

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

    // Skewed continuous ranges format to fixed decimal places so value -> text -> value
    // -> text round-trips identically despite 1-ULP pow() drift across platforms.
    juce::AudioParameterFloatAttributes msAttributes (int decimals)
    {
        return juce::AudioParameterFloatAttributes()
            .withLabel ("ms")
            .withStringFromValueFunction ([decimals] (float value, int maxLen)
            {
                auto text = juce::String (value, decimals);
                return maxLen > 0 ? text.substring (0, maxLen) : text;
            });
    }
}

juce::AudioProcessorValueTreeState::ParameterLayout KeelProcessor::createLayout()
{
    using Float = juce::AudioParameterFloat;
    using Attributes = juce::AudioParameterFloatAttributes;

    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<Float> (inputId, "Input", juce::NormalisableRange<float> { inputLowestDb, inputHighestDb, 0.01f }, 0.0f,
                                         Attributes().withLabel ("dB")));
    layout.add (std::make_unique<Float> (ceilingId, "Ceiling", juce::NormalisableRange<float> { -12.0f, 0.0f, 0.01f }, -1.0f,
                                         Attributes().withLabel ("dB")));
    layout.add (std::make_unique<Float> (attackId, "Attack", skewedRange (0.05f, 5.0f, 1.0f), 1.5f, msAttributes (2)));
    layout.add (std::make_unique<Float> (holdId, "Hold", skewedRange (0.0f, 100.0f, 10.0f), 0.0f, msAttributes (1)));
    layout.add (std::make_unique<Float> (releaseId, "Release", skewedRange (1.0f, 1000.0f, 80.0f), 50.0f, msAttributes (1)));
    layout.add (std::make_unique<juce::AudioParameterChoice> (oversamplingId, "Oversampling",
                                                              juce::StringArray { "Off", "2x", "4x", "8x", "16x", "32x" }, 2));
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

    // M6. Macros: bipolar, 0 changes nothing (see Macros.h), so earlier sessions sound the same.
    const juce::NormalisableRange<float> macroRange { -100.0f, 100.0f, 1.0f };
    layout.add (std::make_unique<Float> (punchDensityId, "Punch / Density", macroRange, 0.0f, Attributes().withLabel ("%")));
    layout.add (std::make_unique<Float> (lowEndStabilityId, "Low-end Stability", macroRange, 0.0f, Attributes().withLabel ("%")));
    layout.add (std::make_unique<Float> (edgeId, "Edge", macroRange, 0.0f, Attributes().withLabel ("%")));

    // Listening: what you hear changes, never what the master is. Off by default.
    layout.add (std::make_unique<juce::AudioParameterChoice> (listenId, "Listen",
                                                              juce::StringArray { "Output", "Compare", "Delta" }, 0));
    layout.add (std::make_unique<juce::AudioParameterChoice> (previewId, "Streaming Preview",
                                                              juce::StringArray { "Off", "-14 LUFS", "-16 LUFS", "Custom" }, 0));
    layout.add (std::make_unique<Float> (previewTargetId, "Preview Target", juce::NormalisableRange<float> { -24.0f, -6.0f, 0.1f }, -14.0f,
                                         Attributes().withLabel ("LUFS")));

    // M7. Dither at the very end, off by default.
    layout.add (std::make_unique<juce::AudioParameterChoice> (ditherId, "Dither",
                                                              juce::StringArray { "No dither", "Dither 24-bit", "Dither 20-bit", "Dither 16-bit" }, 0));
    layout.add (std::make_unique<juce::AudioParameterBool> (ditherShapingId, "Noise Shaping", false));
    // The shape Noise Shaping uses. Gentle is how Keel always shaped, so it's the
    // default and what sessions saved before this parameter load as.
    layout.add (std::make_unique<juce::AudioParameterChoice> (ditherShapeId, "Noise Shape", juce::StringArray { "Gentle", "Hearing" }, 0));

    // The fast stage also catches the crest between its samples, so steady high
    // frequencies don't make the gain wobble. Off by default: earlier sessions sound the same.
    layout.add (std::make_unique<juce::AudioParameterBool> (finePeaksId, "Fine Peaks", false));

    // With true peak on: bound each grid interval's peak instead of aiming the whole
    // grid margin low, so the output comes within about 0.01 dB of the ceiling.
    // Off by default: earlier sessions sound the same.
    layout.add (std::make_unique<juce::AudioParameterBool> (tightTruePeakId, "Tight True Peak", false));

    // Removes DC offset before the limiter, so both polarities reach the ceiling
    // alike. Off by default: earlier sessions sound the same.
    layout.add (std::make_unique<juce::AudioParameterBool> (dcFilterId, "DC Filter", false));

    // Checks the meters against a delivery spec (DeliverySpec.h). Meter-only, off by default.
    {
        juce::StringArray checks { "No check" };
        for (const auto& spec : delivery::specs)
            checks.add (spec.name);
        checks.add ("Custom"); // appended after the published specs: saved choices keep their index
        layout.add (std::make_unique<juce::AudioParameterChoice> (deliveryCheckId, "Delivery Check", checks, 0));
    }

    // The Custom check's figures (delivery::custom). Meter-only like the check itself.
    layout.add (std::make_unique<Float> (deliveryTargetId, "Custom Target",
                                         juce::NormalisableRange<float> { static_cast<float> (delivery::customLowestTarget),
                                                                          static_cast<float> (delivery::customHighestTarget), 0.1f },
                                         -14.0f, Attributes().withLabel ("LUFS")));
    layout.add (std::make_unique<Float> (deliveryToleranceId, "Custom Tolerance",
                                         juce::NormalisableRange<float> { 0.0f, static_cast<float> (delivery::customHighestTolerance), 0.1f },
                                         1.0f, Attributes().withLabel ("LU")));
    layout.add (std::make_unique<Float> (deliveryPeakId, "Custom True Peak",
                                         juce::NormalisableRange<float> { static_cast<float> (delivery::customLowestPeak),
                                                                          static_cast<float> (delivery::customHighestPeak), 0.1f },
                                         -1.0f, Attributes().withLabel ("dBTP")));

    // Look-ahead (and so latency). 5 ms, the most, is how Keel always played, so it's
    // the default and what sessions saved before this parameter load as. Shorter cuts
    // latency and starts the gain moving later before each peak; an attack longer than
    // it is shortened to fit.
    layout.add (std::make_unique<Float> (lookaheadId, "Lookahead", skewedRange (0.1f, static_cast<float> (1000.0 * lookaheadSeconds), 1.5f),
                                         static_cast<float> (1000.0 * lookaheadSeconds), msAttributes (2)));

    // External key: the limiter also listens to the side-chain input, so it can turn
    // the master down for a signal it doesn't play (it never turns it up, and the
    // ceiling still holds). Off by default: earlier sessions sound the same.
    layout.add (std::make_unique<juce::AudioParameterBool> (keyInputId, "Key Input", false));
    layout.add (std::make_unique<Float> (keyGainId, "Key Gain", juce::NormalisableRange<float> { -24.0f, 24.0f, 0.1f }, 0.0f,
                                         Attributes().withLabel ("dB")));

    // Aim: while on, Input moves until the master's integrated loudness reaches the
    // target, then holds (LoudnessAim). It only ever moves Input, so the ceiling and
    // everything else hold. Off by default: earlier sessions sound the same.
    layout.add (std::make_unique<juce::AudioParameterBool> (aimId, "Aim", false));
    layout.add (std::make_unique<Float> (aimTargetId, "Aim Target", juce::NormalisableRange<float> { -24.0f, -6.0f, 0.1f }, -14.0f,
                                         Attributes().withLabel ("LUFS")));

    // The clipper's second-order anti-aliasing in closed form at every oversampling
    // factor, not only at 32x: aliasing falls by up to 25 dB at 8x and 16x. Off by
    // default: earlier sessions sound the same, bit for bit.
    layout.add (std::make_unique<juce::AudioParameterBool> (exactClipId, "Exact Clip", false));

    // With a key, the low-end hold and low-band link read the key's bass, so two
    // instances keyed by the same sum hold alike. Off by default: earlier
    // sessions sound the same, bit for bit (they read the audio, as before).
    layout.add (std::make_unique<juce::AudioParameterBool> (keyLowEndId, "Key Low End", false));
    // Steady link: 0% is off, so earlier sessions play exactly as before.
    layout.add (std::make_unique<Float> (steadyLinkId, "Steady Link", juce::NormalisableRange<float> { 0.0f, 100.0f, 1.0f }, 0.0f,
                                         Attributes().withLabel ("%")));
    // Codec preview: hear and meter the master as a listener gets it. Off by default.
    {
        juce::StringArray names;
        for (const auto& choice : codecChoices)
            names.add (choice.name);
        layout.add (std::make_unique<juce::AudioParameterChoice> (codecPreviewId, "Codec Preview", names, 0));
    }

    return layout;
}

KeelProcessor::KeelProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                          .withInput ("Side-chain", juce::AudioChannelSet::stereo(), false)),
      parameters (*this, nullptr, "Keel", createLayout()),
      settingsHistory (*this)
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
    punchDensityParam = parameters.getRawParameterValue (punchDensityId.getParamID());
    lowEndStabilityParam = parameters.getRawParameterValue (lowEndStabilityId.getParamID());
    edgeParam = parameters.getRawParameterValue (edgeId.getParamID());
    listenParam = parameters.getRawParameterValue (listenId.getParamID());
    previewParam = parameters.getRawParameterValue (previewId.getParamID());
    previewTargetParam = parameters.getRawParameterValue (previewTargetId.getParamID());
    ditherParam = parameters.getRawParameterValue (ditherId.getParamID());
    ditherShapingParam = parameters.getRawParameterValue (ditherShapingId.getParamID());
    ditherShapeParam = parameters.getRawParameterValue (ditherShapeId.getParamID());
    finePeaksParam = parameters.getRawParameterValue (finePeaksId.getParamID());
    tightTruePeakParam = parameters.getRawParameterValue (tightTruePeakId.getParamID());
    dcFilterParam = parameters.getRawParameterValue (dcFilterId.getParamID());
    exactClipParam = parameters.getRawParameterValue (exactClipId.getParamID());
    lookaheadParam = parameters.getRawParameterValue (lookaheadId.getParamID());
    keyInputParam = parameters.getRawParameterValue (keyInputId.getParamID());
    keyGainParam = parameters.getRawParameterValue (keyGainId.getParamID());
    keyLowEndParam = parameters.getRawParameterValue (keyLowEndId.getParamID());
    steadyLinkParam = parameters.getRawParameterValue (steadyLinkId.getParamID());
    aimParam = parameters.getRawParameterValue (aimId.getParamID());
    aimTargetParam = parameters.getRawParameterValue (aimTargetId.getParamID());
    codecPreviewParam = parameters.getRawParameterValue (codecPreviewId.getParamID());
    aim.setGainRange (inputLowestDb, inputHighestDb);

    // Latency changes (oversampling, true peak, look-ahead) are reported from the message thread.
    startTimerHz (10);
}

KeelProcessor::~KeelProcessor()
{
    stopTimer();
}

LimiterChain::Settings KeelProcessor::baseSettings() const noexcept
{
    LimiterChain::Settings settings;
    settings.ceiling = juce::Decibels::decibelsToGain (static_cast<double> (ceilingParam->load()));
    settings.attackSeconds = attackParam->load() / 1000.0;
    settings.holdSeconds = holdParam->load() / 1000.0;
    settings.releaseSeconds = releaseParam->load() / 1000.0;
    settings.oversampling = oversamplingFactors[juce::jlimit (0, 5, juce::roundToInt (oversamplingParam->load()))];
    settings.truePeak = truePeakParam->load() > 0.5f;
    settings.truePeakFactor = truePeakGrids[juce::jlimit (0, 2, juce::roundToInt (truePeakGridParam->load()))];
    settings.lowEndHold = lowEndHoldParam->load() / 100.0;
    settings.releaseAdaptivity = releaseAdaptParam->load() / 100.0;
    settings.ride = rideParam->load() / 100.0;
    settings.stereoLink = stereoLinkParam->load() / 100.0;
    settings.lowBandLink = lowBandLinkParam->load() / 100.0;
    settings.steadyLink = steadyLinkParam->load() / 100.0;
    settings.lowWeight = juce::Decibels::decibelsToGain (static_cast<double> (lowWeightParam->load()), -1000.0);
    settings.midWeight = juce::Decibels::decibelsToGain (static_cast<double> (midWeightParam->load()), -1000.0);
    settings.highWeight = juce::Decibels::decibelsToGain (static_cast<double> (highWeightParam->load()), -1000.0);
    settings.msLink = msLinkParam->load() / 100.0;
    settings.clipBalance = clipBalanceParam->load() / 100.0;
    settings.clipKnee = clipKneeParam->load() / 100.0;
    settings.ditherBits = ditherWordLengths[juce::jlimit (0, 3, juce::roundToInt (ditherParam->load()))];
    settings.ditherShaping = ditherShapingParam->load() > 0.5f;
    settings.ditherShape = juce::jlimit (0, 1, juce::roundToInt (ditherShapeParam->load()));
    settings.finePeaks = finePeaksParam->load() > 0.5f;
    settings.tightTruePeak = tightTruePeakParam->load() > 0.5f;
    settings.dcFilter = dcFilterParam->load() > 0.5f;
    settings.exactClip = exactClipParam->load() > 0.5f;
    settings.keyLowEnd = keyLowEndParam->load() > 0.5f;
    // At the top of the range, the full look-ahead prepare() was given, exactly as before.
    const double lookaheadMs = lookaheadParam->load();
    settings.lookaheadSeconds = lookaheadMs >= 1000.0 * lookaheadSeconds - 1.0e-3 ? 0.0 : lookaheadMs / 1000.0;
    // Snapped to the control's 0.1 dB steps, so 0 dB is exactly unity whatever float rounding the range left.
    settings.keyGain = juce::Decibels::decibelsToGain (std::round (10.0 * keyGainParam->load()) / 10.0, -1000.0);
    return settings;
}

MacroValues KeelProcessor::macroValues() const noexcept
{
    return { punchDensityParam->load() / 100.0, lowEndStabilityParam->load() / 100.0, edgeParam->load() / 100.0 };
}

ListenStage::Settings KeelProcessor::readListenSettings (float inputGainNow) const noexcept
{
    ListenStage::Settings s;
    s.mode = static_cast<ListenStage::Mode> (juce::jlimit (0, 2, juce::roundToInt (listenParam->load())));
    const int preview = juce::jlimit (0, 3, juce::roundToInt (previewParam->load()));
    s.preview = preview != 0;
    s.previewTargetLufs = preview == 3 ? static_cast<double> (previewTargetParam->load()) : previewTargets[preview];
    s.inputGain = inputGainNow;
    s.dcFilter = dcFilterParam->load() > 0.5f;
    return s;
}

void KeelProcessor::timerCallback()
{
    const int needed = latencyNeeded.load();
    if (needed != getLatencySamples())
        setLatencySamples (needed);
    applyAim();
    applyCodecPreview();
}

void KeelProcessor::applyCodecPreview()
{
    codecPreview.setCodec (juce::roundToInt (codecPreviewParam->load()));
}

void KeelProcessor::applyAim()
{
    // A bounce outruns this timer's clock: moves would land at random, a different master each time.
    if (isNonRealtime())
        return;
    if (aimParam->load() < 0.5f || aimState.load() == AimState::off || ! aimHasTarget.load())
        return;
    const float wanted = aimGainDb.load();
    if (! std::isfinite (wanted) || std::abs (wanted - inputParam->load()) <= 0.005f)
        return;
    auto* parameter = parameters.getParameter (inputId.getParamID());
    const SettingsHistory::Unrecorded quiet (settingsHistory);
    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost (parameter->convertTo0to1 (wanted));
    parameter->endChangeGesture();
}

void KeelProcessor::runAim (int numSamples) noexcept
{
    const bool on = aimParam->load() > 0.5f;
    if (on != aimWasOn)
    {
        aimWasOn = on;
        aim.reset();
        aimSamplesToHop = aimHopSamples;
        aimHasTarget.store (false);
        aimGainDb.store (inputParam->load());
        aimState.store (on ? AimState::measuring : AimState::off);
    }
    if (! on || numSamples <= 0)
        return;

    // Once per 100 ms of audio, as the meters update.
    aimSamplesToHop -= numSamples;
    while (aimSamplesToHop <= 0)
    {
        aimSamplesToHop += aimHopSamples;
        aim.setTarget (aimTargetParam->load());
        const auto& in = listen.getInputMeter();
        const double gain = aim.hop (in.getMomentary(), listen.getOutputMeter().getMomentary(), in.getIntegrated(), inputParam->load());
        aimGainDb.store (static_cast<float> (gain));
        aimErrorLu.store (static_cast<float> (aim.getErrorLu()));
        aimState.store (aim.isAtLimit() ? AimState::atLimit : (aim.isSettled() ? AimState::settled : AimState::measuring));
        aimHasTarget.store (true);
    }
}

bool KeelProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    if (layouts.getMainInputChannelSet() != out)
        return false;

    // The side-chain (key) input: off, mono or stereo.
    if (layouts.inputBuses.size() > 1)
    {
        const auto key = layouts.getChannelSet (true, 1);
        if (! key.isDisabled() && key != juce::AudioChannelSet::mono() && key != juce::AudioChannelSet::stereo())
            return false;
    }
    return true;
}

void KeelProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    audioResetRequested = false; // everything is made afresh here
    if (! std::isfinite (sampleRate) || sampleRate < 8000.0)
        sampleRate = 48000.0;
    else
        sampleRate = std::min (sampleRate, 768000.0);

    maxBlock = juce::jmax (samplesPerBlock, 32);
    const int channels = juce::jmax (1, getMainBusNumOutputChannels());
    limiter.prepare (sampleRate, channels, maxBlock, lookaheadSeconds, maxHoldSeconds);

    // The listening delay must cover the longest latency any setting can have.
    int maxLatency = 0;
    for (int factor : oversamplingFactors)
        for (int grid : { 0, 4, 8, 16 })
        {
            auto candidate = effectiveSettings();
            candidate.oversampling = factor;
            candidate.truePeak = grid != 0;
            candidate.truePeakFactor = grid == 0 ? 8 : grid;
            candidate.lookaheadSeconds = 0.0; // the longest
            maxLatency = juce::jmax (maxLatency, limiter.latencyFor (candidate));
        }
    listen.prepare (sampleRate, channels, maxBlock, maxLatency);
    codecPreview.prepare (sampleRate, maxBlock);
    applyCodecPreview();

    limiter.setSettings (effectiveSettings());
    latencyNeeded = limiter.getLatencySamples();
    setLatencySamples (latencyNeeded.load());

    aimHopSamples = juce::jmax (1, juce::roundToInt (sampleRate * LoudnessAim::hopSeconds));
    aimSamplesToHop = aimHopSamples;
    aim.reset();
    aimWasOn = aimParam->load() > 0.5f;
    aimHasTarget.store (false);
    aimGainDb.store (inputParam->load());
    aimState.store (aimWasOn ? AimState::measuring : AimState::off);

    inputGain.reset (sampleRate, 0.02);
    inputGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (inputParam->load()));
}

void KeelProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) KEEL_NONBLOCKING
{
    processAll (buffer, false);
}

void KeelProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) KEEL_NONBLOCKING
{
    processAll (buffer, true);
}

void KeelProcessor::processAll (juce::AudioBuffer<float>& buffer, bool bypassed) noexcept KEEL_NONBLOCKING
{
    juce::ScopedNoDenormals noDenormals;

    // The main bus only: with a side-chain connected, the host's buffer also holds the key.
    auto main = getBusBuffer (buffer, false, 0);
    for (int ch = getMainBusNumInputChannels(); ch < main.getNumChannels(); ++ch)
        main.clear (ch, 0, main.getNumSamples());

    // The key, if Key Input is on and the host sends one.
    const float* keyChannels[16] {};
    int keyCount = 0;
    if (keyInputParam->load() > 0.5f && getBusCount (true) > 1)
        if (auto* keyBus = getBus (true, 1); keyBus != nullptr && keyBus->isEnabled())
        {
            auto key = getBusBuffer (buffer, true, 1);
            keyCount = juce::jmin (key.getNumChannels(), 16);
            for (int ch = 0; ch < keyCount; ++ch)
                keyChannels[ch] = key.getReadPointer (ch);
        }
    keyConnected = keyCount > 0;

    // Changing oversampling, true peak or look-ahead allocates nothing; the new latency is
    // reported to the host from the timer.
    limiter.setSettings (effectiveSettings());
    latencyNeeded = limiter.getLatencySamples();

    if (audioResetRequested.exchange (false))
    {
        limiter.reset();
        listen.clearAudio();
        codecPreview.reset();
        inputGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (inputParam->load()));
    }

    if (meterResetRequested.exchange (false))
    {
        listen.resetIntegrated();
        codecPreview.resetPeak();
        aim.reset(); // Aim's history of the song starts again with the meters'
        aimSamplesToHop = aimHopSamples;
        aimHasTarget.store (false);
        aimGainDb.store (inputParam->load());
    }

    // Apply Aim enable/disable transitions before chunking so aimSamplesToHop is up to date.
    runAim (0);

    const int numChannels = main.getNumChannels();
    const int numSamples = main.getNumSamples();
    if (numChannels <= 0 || numSamples <= 0)
        return;

    inputGain.setTargetValue (juce::Decibels::decibelsToGain (inputParam->load()));
    auto listenSettings = readListenSettings (inputGain.getTargetValue());
    listenSettings.bypass = bypassed;
    auto* const* channels = main.getArrayOfWritePointers();
    float* chunk[16];
    const float* keyChunk[16];
    float deepest = 0.0f;
    const int used = juce::jmin (numChannels, 16);
    // Aim waits while nobody hears what it does, and holds Input still through a bounce.
    const bool aimOn = aimWasOn && ! bypassed && ! isNonRealtime();

    for (int start = 0; start < numSamples;)
    {
        int count = juce::jmin (maxBlock, numSamples - start);
        if (aimOn && aimSamplesToHop > 0)
            count = juce::jmin (count, aimSamplesToHop);

        for (int ch = 0; ch < used; ++ch)
        {
            chunk[ch] = channels[ch] + start;
            float* data = chunk[ch];
            for (int i = 0; i < count; ++i)
                if (! std::isfinite (data[i]))
                    data[i] = 0.0f;
        }

        // The untouched input, for Compare and Delta.
        listen.captureDry (chunk, used, count);

        if (inputGain.isSmoothing())
            for (int i = 0; i < count; ++i)
            {
                const float g = inputGain.getNextValue();
                for (int ch = 0; ch < used; ++ch)
                    chunk[ch][i] *= g;
            }
        else
            for (int ch = 0; ch < used; ++ch)
                juce::FloatVectorOperations::multiply (chunk[ch], inputGain.getTargetValue(), count);

        for (int ch = 0; ch < keyCount; ++ch)
            keyChunk[ch] = keyChannels[ch] + start;
        limiter.process (chunk, used, count, keyCount > 0 ? keyChunk : nullptr, keyCount);
        deepest = juce::jmax (deepest, -juce::Decibels::gainToDecibels (limiter.getCurrentGain(), -100.0f));

        // The codec preview: not in a bounce, which is always the master itself, and not in
        // Delta, where its delay would leave nothing lined up.
        const bool encoded = codecPreview.process (chunk, used, count, ! isNonRealtime(), listenSettings.mode != ListenStage::Mode::delta);
        listenSettings.heardInstead = encoded ? codecPreview.heard() : nullptr;

        listen.render (chunk, used, count, latencyNeeded.load(), listenSettings);
        if (aimOn)
            runAim (count);

        start += count;
    }

    publishMeters (deepest);
}

void KeelProcessor::publishMeters (float gainReduction) noexcept
{
    constexpr float floor = -100.0f;
    const auto& out = listen.getOutputMeter();
    meters.momentary = toDisplay (out.getMomentary(), floor);
    meters.shortTerm = toDisplay (out.getShortTerm(), floor);
    meters.integrated = toDisplay (out.getIntegrated(), floor);
    meters.loudnessRange = static_cast<float> (out.getLoudnessRange());
    meters.truePeak = toDisplay (out.getTruePeakDb(), floor);
    meters.inputShortTerm = toDisplay (listen.getInputMeter().getShortTerm(), floor);
    meters.matchGain = static_cast<float> (listen.getMatchGainDb());
    meters.previewGain = static_cast<float> (listen.getPreviewGainDb());
    const auto& distortion = listen.getDistortionMeter();
    auto reading = [] (bool measured, double db)
    {
        return measured ? static_cast<float> (std::clamp (db, -150.0, 50.0)) : std::numeric_limits<float>::quiet_NaN();
    };
    meters.distortion = reading (distortion.hasRecentReading(), distortion.getRecentDb());
    meters.distortionOverall = reading (distortion.hasOverallReading(), distortion.getOverallDb());
    const float decoded = codecPreview.getTruePeak();
    meters.codecTruePeak = decoded > 0.0f ? juce::Decibels::gainToDecibels (decoded, floor) : std::numeric_limits<float>::quiet_NaN();
    meters.gainReduction = gainReduction;

    float previous = meters.gainReductionPeak.load();
    while (gainReduction > previous && ! meters.gainReductionPeak.compare_exchange_weak (previous, gainReduction))
    {
    }
}

juce::AudioProcessorEditor* KeelProcessor::createEditor()
{
    return new EditorWindow (*this);
}

void KeelProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = parameters.copyState();
    state.setProperty ("stateVersion", stateVersion, nullptr);
    settingsHistory.save (state);
    // Only when it isn't 100 %, so other sessions are written as before.
    const float scale = interfaceScale.load();
    state.removeProperty (interfaceScaleProperty, nullptr);
    if (std::abs (scale - 1.0f) > 1.0e-3f)
        state.setProperty (interfaceScaleProperty, scale, nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void KeelProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        if (xml->hasTagName (parameters.state.getType()))
        {
            auto tree = juce::ValueTree::fromXml (*xml);
            if (! tree.isValid())
                return;

            // Drop any PARAM element whose value is non-finite (e.g. NaN, Inf,
            // or float overflow from a corrupted preset), so APVTS restores its default.
            for (int i = tree.getNumChildren() - 1; i >= 0; --i)
            {
                const auto child = tree.getChild (i);
                if (child.hasType ("PARAM") && child.hasProperty ("value"))
                {
                    const auto val = child.getProperty ("value");
                    const auto lower = val.toString().trim().toLowerCase();
                    const double d = static_cast<double> (val);
                    const bool bad = lower.contains ("nan") || lower.contains ("inf")
                                  || ! std::isfinite (d)
                                  || ! std::isfinite (static_cast<float> (d));
                    if (bad)
                        tree.removeChild (i, nullptr);
                }
            }

            settingsHistory.load (tree);
            const auto scale = static_cast<float> (tree.getProperty (interfaceScaleProperty, 1.0f));
            interfaceScale = std::isfinite (scale) ? scale : 1.0f; // the window holds it to its limits
            parameters.replaceState (tree);
            aimHasTarget.store (false);
            aimGainDb.store (inputParam->load());
        }
    }
}

} // namespace keel

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new keel::KeelProcessor();
}
