#include "LimiterChain.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace keel
{

int LimiterChain::factorIndex (int factor) noexcept
{
    return std::clamp (std::bit_width (static_cast<unsigned> (std::max (factor, 1))) - 1, 0, 4);
}

int LimiterChain::detectorIndex (int factor) noexcept
{
    if (factor <= 1)
        return 0;
    if (factor <= 4)
        return 1;
    if (factor <= 8)
        return 2;
    return 3;
}

void LimiterChain::prepare (double newSampleRate, int numChannels, int maxBlockSize, double lookaheadSeconds, double maxHoldSeconds)
{
    sampleRate = newSampleRate;
    channelCount = std::max (numChannels, 1);
    maxBlock = std::max (maxBlockSize, 1);

    // The look-ahead is a whole number of base-rate samples at every factor, so
    // the total latency is too.
    lookaheadBase = std::max (1, static_cast<int> (std::lround (lookaheadSeconds * sampleRate)));

    slowStage.prepare (sampleRate);
    oversampler.prepare (channelCount, maxBlock, maxOversampling);

    for (int i = 0; i < static_cast<int> (peakStages.size()); ++i)
    {
        const double rate = sampleRate * (1 << i);
        const double lookahead = static_cast<double> (lookaheadBase << i) / rate;
        peakStages[static_cast<std::size_t> (i)].prepare (rate, channelCount, lookahead, maxHoldSeconds);
    }

    constexpr std::array<int, 4> detectorFactors { 1, 4, 8, 16 };
    for (std::size_t i = 0; i < safetyStages.size(); ++i)
        safetyStages[i].prepare (sampleRate, channelCount, maxBlock, detectorFactors[i], maxHoldSeconds);

    applySettings (true);
}

void LimiterChain::reset() noexcept
{
    slowStage.reset();
    oversampler.reset();
    for (auto& s : peakStages)
        s.reset();
    for (auto& s : safetyStages)
        s.reset();
}

void LimiterChain::setSettings (const Settings& newSettings) noexcept
{
    const bool structural = newSettings.oversampling != settings.oversampling
                         || newSettings.truePeak != settings.truePeak
                         || (newSettings.truePeak && newSettings.truePeakFactor != settings.truePeakFactor);
    settings = newSettings;
    applySettings (structural || peak == nullptr);
}

void LimiterChain::applySettings (bool structural) noexcept
{
    settings.oversampling = 1 << factorIndex (settings.oversampling);
    settings.truePeakFactor = std::clamp (settings.truePeakFactor, 4, 16);

    if (structural)
    {
        oversampler.setFactor (settings.oversampling);
        peak = &peakStages[static_cast<std::size_t> (factorIndex (settings.oversampling))];
        peak->reset();
        safety = safetyActive (settings) ? &safetyStages[static_cast<std::size_t> (detectorIndex (safetyFactor (settings)))] : nullptr;
        if (safety != nullptr)
            safety->reset();
    }

    // The main stage aims where the safety stage would, so in steady state the
    // safety stage has nothing to do (it's there for what slips through).
    PeakLimiter::Settings peakSettings;
    peakSettings.ceiling = settings.ceiling * (safetyActive (settings) ? TruePeakStage::marginFor (safetyFactor (settings)) : 1.0);
    peakSettings.attackSeconds = settings.attackSeconds;
    peakSettings.holdSeconds = settings.holdSeconds;
    peakSettings.releaseSeconds = settings.releaseSeconds;
    peakSettings.lowEndHold = settings.lowEndHold;
    peakSettings.releaseAdaptivity = settings.releaseAdaptivity;
    peakSettings.stereoLink = settings.stereoLink;
    peakSettings.lowBandLink = settings.lowBandLink;
    peak->setSettings (peakSettings);

    SlowStage::Settings slowSettings;
    slowSettings.ceiling = settings.ceiling;
    slowSettings.amount = settings.ride;
    slowSettings.releaseSeconds = settings.rideReleaseSeconds;
    slowSettings.releaseAdaptivity = settings.releaseAdaptivity;
    slowSettings.lowWeight = settings.lowWeight;
    slowSettings.midWeight = settings.midWeight;
    slowSettings.highWeight = settings.highWeight;
    slowSettings.msLink = settings.msLink;
    slowStage.setSettings (slowSettings);

    if (safety != nullptr)
    {
        safety->setCeiling (settings.ceiling);
        safety->setLowEndHold (settings.lowEndHold);
    }
}

int LimiterChain::latencyFor (const Settings& candidate) const noexcept
{
    const int factor = 1 << factorIndex (candidate.oversampling);
    int latency = oversampler.latencyForFactor (factor) + lookaheadBase;
    if (safetyActive (candidate))
        latency += safetyStages[static_cast<std::size_t> (detectorIndex (safetyFactor (candidate)))].getLatencySamples();
    return latency;
}

int LimiterChain::getLatencySamples() const noexcept
{
    return latencyFor (settings);
}

void LimiterChain::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    const int used = std::min (numChannels, channelCount);
    float* pointers[16];
    const int pointerCount = std::min (used, 16);

    for (int start = 0; start < numSamples; start += maxBlock)
    {
        const int count = std::min (maxBlock, numSamples - start);
        for (int ch = 0; ch < pointerCount; ++ch)
            pointers[ch] = channels[ch] + start;

        slowStage.process (pointers, pointerCount, count);

        if (settings.oversampling > 1)
        {
            auto* const* up = oversampler.upsample (pointers, pointerCount, count);
            peak->process (up, pointerCount, count * settings.oversampling);
            oversampler.downsample (pointers, pointerCount, count);
        }
        else
        {
            peak->process (pointers, pointerCount, count);
        }

        if (safety != nullptr)
            safety->process (pointers, pointerCount, count);
    }
}

float LimiterChain::getCurrentGain() const noexcept
{
    return slowStage.getCurrentGain() * (peak != nullptr ? peak->getCurrentGain() : 1.0f);
}

std::uint64_t LimiterChain::getSafetyCatches() const noexcept
{
    std::uint64_t total = peak != nullptr ? peak->getSafetyCatches() : 0;
    if (safety != nullptr)
        total += safety->getSafetyCatches();
    return total;
}

} // namespace keel
