#include "LimiterChain.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace keel
{

int LimiterChain::factorIndex (int factor) noexcept
{
    return std::clamp (static_cast<int> (std::bit_width (static_cast<unsigned> (std::max (factor, 1)))) - 1, 0, 5);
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
    if (! std::isfinite (newSampleRate) || newSampleRate < 8000.0)
        newSampleRate = 48000.0;
    else
        newSampleRate = std::min (newSampleRate, 768000.0);

    const double safeLookahead = (std::isfinite (lookaheadSeconds) && lookaheadSeconds > 0.0) ? lookaheadSeconds : 0.0;
    const double safeMaxHold = (std::isfinite (maxHoldSeconds) && maxHoldSeconds > 0.0) ? maxHoldSeconds : 0.0;

    sampleRate = newSampleRate;
    channelCount = std::max (numChannels, 1);
    maxBlock = std::max (maxBlockSize, 1);

    // The look-ahead is a whole number of base-rate samples at every factor, so
    // the total latency is too.
    maxLookaheadBase = std::max (1, static_cast<int> (std::lround (safeLookahead * sampleRate)));

    dcFilter.prepare (sampleRate, channelCount);
    slowStage.prepare (sampleRate);
    dither.prepare (sampleRate);
    clipper.prepare (channelCount);
    oversampler.prepare (channelCount, maxBlock, maxOversampling);
    keyOversampler.prepare (channelCount, maxBlock, maxOversampling);
    keyLevel.assign (static_cast<std::size_t> (maxBlock), 0.0f);
    keyLimit.assign (static_cast<std::size_t> (maxBlock) * maxOversampling, 1.0f);
    keyPeak.assign (static_cast<std::size_t> (maxBlock) * maxOversampling, 0.0f);
    keyMono.assign (static_cast<std::size_t> (maxBlock) * maxOversampling, 0.0);
    slowGains.assign (static_cast<std::size_t> (maxBlock), 1.0);
    keyScaled.assign (static_cast<std::size_t> (channelCount), std::vector<float> (static_cast<std::size_t> (maxBlock), 0.0f));
    keyRunning = false;

    for (int i = 0; i < static_cast<int> (peakStages.size()); ++i)
    {
        const double rate = sampleRate * (1 << i);
        const double lookahead = static_cast<double> (maxLookaheadBase << i) / rate;
        // Oversampled by 2^i, the signal (base band) moves at most pi / 2^i per sample.
        peakStages[static_cast<std::size_t> (i)].prepare (rate, channelCount, lookahead, safeMaxHold, 3.141592653589793 / (1 << i));
    }

    constexpr std::array<int, 4> detectorFactors { 1, 4, 8, 16 };
    for (std::size_t i = 0; i < safetyStages.size(); ++i)
        safetyStages[i].prepare (sampleRate, channelCount, maxBlock, detectorFactors[i], safeMaxHold);

    applySettings (true);
}

void LimiterChain::reset() noexcept
{
    dcFilter.reset();
    slowStage.reset();
    clipper.reset();
    oversampler.reset();
    keyOversampler.reset();
    keyRunning = false;
    for (auto& s : peakStages)
        s.reset();
    for (auto& s : safetyStages)
        s.reset();
    dither.reset();
}

double LimiterChain::limitTargetFor (const Settings& s) noexcept
{
    if (s.ditherBits <= 0)
        return s.ceiling;
    const double margin = ditherShapeFor (s) == Dither::Shape::hearing ? hearingDitherMarginLsb : ditherMarginLsb;
    return s.ceiling - margin * Dither::lsbFor (s.ditherBits);
}

Dither::Shape LimiterChain::ditherShapeFor (const Settings& s) noexcept
{
    if (! s.ditherShaping)
        return Dither::Shape::flat;
    return s.ditherShape == 1 ? Dither::Shape::hearing : Dither::Shape::gentle;
}

void LimiterChain::setSettings (const Settings& newSettings) noexcept
{
    Settings normalized = newSettings;
    normalized.oversampling = 1 << factorIndex (normalized.oversampling);
    normalized.truePeakFactor = std::clamp (normalized.truePeakFactor, 4, 16);
    if (peak != nullptr && normalized == settings)
        return;

    const bool structural = normalized.oversampling != settings.oversampling
                         || normalized.truePeak != settings.truePeak
                         || (normalized.truePeak && normalized.truePeakFactor != settings.truePeakFactor)
                         || lookaheadFor (normalized) != lookaheadFor (settings);
    settings = normalized;
    applySettings (structural || peak == nullptr);
}

void LimiterChain::applySettings (bool structural) noexcept
{
    settings.oversampling = 1 << factorIndex (settings.oversampling);
    settings.truePeakFactor = std::clamp (settings.truePeakFactor, 4, 16);

    if (structural)
    {
        oversampler.setFactor (settings.oversampling);
        keyOversampler.setFactor (settings.oversampling);
        const int index = factorIndex (settings.oversampling);
        peak = &peakStages[static_cast<std::size_t> (index)];
        // A whole number of base-rate samples at every factor, as in prepare().
        peak->setLookahead (static_cast<double> (lookaheadFor (settings) << index) / (sampleRate * (1 << index)));
        peak->reset();
        safety = safetyActive (settings) ? &safetyStages[static_cast<std::size_t> (detectorIndex (safetyFactor (settings)))] : nullptr;
        if (safety != nullptr)
            safety->reset();
        clipper.reset();
    }

    // Switching the clipper on starts it from silence, so no stale state clicks.
    const bool wantClipper = settings.clipBalance > 0.0;
    if (wantClipper && ! clipperOn)
        clipper.reset();
    clipperOn = wantClipper;

    // The main stage aims where the safety stage would, so in steady state the
    // safety stage has nothing to do (it's there for what slips through).
    const double target = limitTargetFor (settings);
    PeakLimiter::Settings peakSettings;
    peakSettings.ceiling = target * safetyMarginFor (settings);
    peakSettings.attackSeconds = settings.attackSeconds;
    peakSettings.holdSeconds = settings.holdSeconds;
    peakSettings.releaseSeconds = settings.releaseSeconds;
    peakSettings.lowEndHold = settings.lowEndHold;
    peakSettings.releaseAdaptivity = settings.releaseAdaptivity;
    peakSettings.stereoLink = settings.stereoLink;
    peakSettings.lowBandLink = settings.lowBandLink;
    peakSettings.steadyLink = settings.steadyLink;
    peakSettings.finePeaks = settings.finePeaks;
    peak->setSettings (peakSettings);

    clipper.setThreshold (peakSettings.ceiling * clipThresholdFor (settings));
    clipper.setKnee (settings.clipKnee);
    clipper.setOrder (settings.clipOrder);
    // 32x is where the subtracted form starts to lose precision; earlier factors
    // keep it, bit for bit, unless Exact clip asks for the closed form there too
    // (see Clipper::setExactPieces).
    clipper.setExactPieces (settings.oversampling >= 32 || settings.exactClip);

    dcFilter.setEnabled (settings.dcFilter);

    dither.setBits (settings.ditherBits);
    dither.setShape (ditherShapeFor (settings));

    SlowStage::Settings slowSettings;
    slowSettings.ceiling = target;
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
        safety->setTight (settings.truePeak && settings.tightTruePeak);
        safety->setCeiling (target);
        safety->setLowEndHold (settings.lowEndHold);
    }
}

double LimiterChain::safetyMarginFor (const Settings& s) noexcept
{
    if (! s.truePeak)
        return 1.0; // sample-peak safety (or none)
    return s.tightTruePeak ? TruePeakStage::tightMarginFor (s.truePeakFactor) : TruePeakStage::marginFor (s.truePeakFactor);
}

double LimiterChain::clipThresholdFor (const Settings& s) noexcept
{
    const double balance = std::clamp (s.clipBalance, 0.0, 1.0);
    return std::pow (10.0, clipRangeDb * (1.0 - balance) / 20.0);
}

int LimiterChain::lookaheadFor (const Settings& s) const noexcept
{
    if (s.lookaheadSeconds <= 0.0)
        return maxLookaheadBase;
    return std::clamp (static_cast<int> (std::lround (s.lookaheadSeconds * sampleRate)), 1, maxLookaheadBase);
}

int LimiterChain::latencyFor (const Settings& candidate) const noexcept
{
    const int factor = 1 << factorIndex (candidate.oversampling);
    int latency = oversampler.latencyForFactor (factor) + lookaheadFor (candidate);
    if (safetyActive (candidate))
        latency += safetyStages[static_cast<std::size_t> (detectorIndex (safetyFactor (candidate)))].getLatencySamples();
    return latency;
}

int LimiterChain::getLatencySamples() const noexcept
{
    return latencyFor (settings);
}

void LimiterChain::process (float* const* channels, int numChannels, int numSamples) noexcept KEEL_NONBLOCKING
{
    process (channels, numChannels, numSamples, nullptr, 0);
}

void LimiterChain::process (float* const* channels, int numChannels, int numSamples, const float* const* key, int keyChannels) noexcept KEEL_NONBLOCKING
{
    if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
        return;

    const int used = std::min (numChannels, channelCount);
    float* pointers[16];
    const int pointerCount = std::min (used, 16);

    const int keyUsed = key != nullptr ? std::min ({ keyChannels, channelCount, 16 }) : 0;
    const bool keyed = keyUsed > 0;
    // A key that starts (again) starts its filters from silence, not stale state.
    if (keyed && ! keyRunning)
        keyOversampler.reset();
    keyRunning = keyed;
    const float keyGain = std::isfinite (settings.keyGain) ? static_cast<float> (std::max (0.0, settings.keyGain)) : 1.0f;
    const float* keyPointers[16];

    for (int start = 0; start < numSamples; start += maxBlock)
    {
        const int count = std::min (maxBlock, numSamples - start);
        for (int ch = 0; ch < pointerCount; ++ch)
        {
            pointers[ch] = channels[ch] + start;
            float* data = pointers[ch];
            for (int i = 0; i < count; ++i)
                if (! std::isfinite (data[i]))
                    data[i] = 0.0f;
        }

        dcFilter.process (pointers, pointerCount, count);

        if (keyed)
        {
            // The slow stage reads the key at the base rate, beside the audio,
            // and the key is turned down with the audio, so the fast stage sees
            // the key as it sees the audio: after the ride.
            for (int ch = 0; ch < keyUsed; ++ch)
            {
                const float* in = key[ch] + start;
                float* scaled = keyScaled[static_cast<std::size_t> (ch)].data();
                for (int i = 0; i < count; ++i)
                {
                    const float sample = std::isfinite (in[i]) ? in[i] : 0.0f;
                    const float product = sample * keyGain;
                    scaled[i] = std::isfinite (product) ? product : 0.0f;
                }
                keyPointers[ch] = scaled;
            }
            for (int i = 0; i < count; ++i)
            {
                float level = 0.0f;
                for (int ch = 0; ch < keyUsed; ++ch)
                    level = std::max (level, std::abs (keyPointers[ch][i]));
                keyLevel[static_cast<std::size_t> (i)] = level;
            }
            slowStage.process (pointers, pointerCount, count, keyLevel.data(), slowGains.data());
            for (int ch = 0; ch < keyUsed; ++ch)
            {
                float* scaled = keyScaled[static_cast<std::size_t> (ch)].data();
                for (int i = 0; i < count; ++i)
                    if (slowGains[static_cast<std::size_t> (i)] != 1.0)
                        scaled[i] = static_cast<float> (scaled[i] * slowGains[static_cast<std::size_t> (i)]);
            }
        }
        else
        {
            slowStage.process (pointers, pointerCount, count);
        }

        // The fast stage reads the key at its own rate, through the same
        // oversampling filters as the audio, so the two stay lined up.
        const float* limit = nullptr;
        const float* bassLevel = nullptr;
        const double* bassMono = nullptr;
        if (keyed)
        {
            const int factor = settings.oversampling;
            const int topCount = count * factor;
            const float* const* keyTop = keyPointers;
            if (factor > 1)
                keyTop = keyOversampler.upsample (keyPointers, keyUsed, count);
            const float target = peak->getCeiling();
            const bool lowEnd = settings.keyLowEnd;
            for (int j = 0; j < topCount; ++j)
            {
                float level = 0.0f;
                double sum = 0.0;
                for (int ch = 0; ch < keyUsed; ++ch)
                {
                    level = std::max (level, std::abs (keyTop[ch][j]));
                    sum += keyTop[ch][j];
                }
                keyLimit[static_cast<std::size_t> (j)] = level > target ? target / level : 1.0f;
                if (lowEnd)
                {
                    // As the fast stage reads the audio: linked peak, mono average.
                    keyPeak[static_cast<std::size_t> (j)] = level;
                    keyMono[static_cast<std::size_t> (j)] = sum / keyUsed;
                }
            }
            limit = keyLimit.data();
            if (lowEnd)
            {
                bassLevel = keyPeak.data();
                bassMono = keyMono.data();
            }
        }

        if (settings.oversampling > 1)
        {
            auto* const* up = oversampler.upsample (pointers, pointerCount, count);
            if (clipperOn)
                clipper.process (up, pointerCount, count * settings.oversampling);
            peak->process (up, pointerCount, count * settings.oversampling, limit, bassLevel, bassMono);
            oversampler.downsample (pointers, pointerCount, count);
        }
        else
        {
            if (clipperOn)
                clipper.process (pointers, pointerCount, count);
            peak->process (pointers, pointerCount, count, limit, bassLevel, bassMono);
        }

        if (safety != nullptr)
            safety->process (pointers, pointerCount, count);

        dither.process (pointers, pointerCount, count, settings.ceiling);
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
