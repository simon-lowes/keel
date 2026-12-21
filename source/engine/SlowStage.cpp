#include "SlowStage.h"

#include <algorithm>
#include <cmath>

namespace keel
{

namespace
{
    // Program-dependent release: reduction averaged over this long; at this
    // depth (6 dB, in nepers) or more the release is at its slowest.
    constexpr double depthAverageSeconds = 2.0;
    constexpr double depthForSlowest = 0.6907755278982137;
    constexpr double slowestReleaseFactor = 5.0;

    // Below this (about 1e-5 dB) the envelope is snapped to zero, so the gain
    // returns to exactly 1.
    constexpr double negligible = 1.0e-6;
}

void SlowStage::prepare (double newSampleRate) noexcept
{
    if (! std::isfinite (newSampleRate) || newSampleRate < 8000.0)
        newSampleRate = 48000.0;
    else
        newSampleRate = std::min (newSampleRate, 768000.0);

    sampleRate = newSampleRate;
    depthCoefficient = std::exp (-1.0 / (depthAverageSeconds * sampleRate));
    for (auto& splitter : splitters)
        splitter.prepare (sampleRate);
    applySettings();
    reset();
}

void SlowStage::reset() noexcept
{
    envelope = 0.0;
    depthAverage = 0.0;
    lastGain = 1.0f;
    splittersFresh = false;
}

void SlowStage::setSettings (const Settings& newSettings) noexcept
{
    settings = newSettings;
    applySettings();
}

void SlowStage::applySettings() noexcept
{
    const double safeCeiling = std::isfinite (settings.ceiling) ? settings.ceiling : 1.0;
    logCeiling = std::log (std::max (1.0e-6, safeCeiling));
    const double safeAttack = std::isfinite (settings.attackSeconds) ? settings.attackSeconds : 0.0;
    attackCoefficient = std::exp (-1.0 / std::max (1.0, safeAttack * sampleRate));
    const double safeRelease = std::isfinite (settings.releaseSeconds) ? settings.releaseSeconds : 0.25;
    releaseSamples = std::max (1.0, safeRelease * sampleRate);

    lowWeight = std::clamp (std::isfinite (settings.lowWeight) ? settings.lowWeight : 1.0, 0.0, 4.0);
    midWeight = std::clamp (std::isfinite (settings.midWeight) ? settings.midWeight : 1.0, 0.0, 4.0);
    highWeight = std::clamp (std::isfinite (settings.highWeight) ? settings.highWeight : 1.0, 0.0, 4.0);
    msLink = std::clamp (std::isfinite (settings.msLink) ? settings.msLink : 1.0, 0.0, 1.0);
    splitBands = lowWeight != 1.0 || midWeight != 1.0 || highWeight != 1.0;
    weightedDetection = splitBands || msLink != 1.0;
}

double SlowStage::detectorLevel (float* const* channels, int numChannels, int i) noexcept
{
    auto weigh = [this] (std::size_t index, double x)
    {
        const double level = std::abs (x);
        return splitBands ? level * splitters[index].weightFactor (x, lowWeight, midWeight, highWeight) : level;
    };

    if (numChannels == 1)
    {
        const float s = channels[0][i];
        return weigh (0, std::isfinite (s) ? static_cast<double> (s) : 0.0);
    }

    // Exact in double: sums and halves of two floats.
    const double left = std::isfinite (channels[0][i]) ? static_cast<double> (channels[0][i]) : 0.0;
    const double right = std::isfinite (channels[1][i]) ? static_cast<double> (channels[1][i]) : 0.0;
    double level = weigh (0, 0.5 * (left + right)) + msLink * weigh (1, 0.5 * (left - right));

    // Any channels past the first two count as they are.
    for (int ch = 2; ch < numChannels; ++ch)
    {
        const float s = channels[ch][i];
        if (std::isfinite (s))
            level = std::max (level, static_cast<double> (std::abs (s)));
    }
    return level;
}

void SlowStage::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    process (channels, numChannels, numSamples, nullptr, nullptr);
}

void SlowStage::process (float* const* channels, int numChannels, int numSamples, const float* keyLevel, double* gains) noexcept
{
    if (numSamples <= 0)
        return;

    const double amount = std::clamp (std::isfinite (settings.amount) ? settings.amount : 0.0, 0.0, 1.0);
    if (amount <= 0.0)
    {
        reset();
        if (gains != nullptr)
            std::fill (gains, gains + numSamples, 1.0);
        return;
    }

    const int usedChannels = (channels != nullptr && numChannels > 0) ? numChannels : 0;
    const double adaptivity = std::clamp (std::isfinite (settings.releaseAdaptivity) ? settings.releaseAdaptivity : 0.0, 0.0, 1.0);

    for (int i = 0; i < numSamples; ++i)
    {
        for (int ch = 0; ch < usedChannels; ++ch)
            if (! std::isfinite (channels[ch][i]))
                channels[ch][i] = 0.0f;

        double level = 0.0;
        if (weightedDetection && usedChannels > 0)
        {
            // Filters that have been idle start from rest, not from stale state.
            if (splitBands && ! splittersFresh)
                for (auto& splitter : splitters)
                    splitter.reset();
            splittersFresh = splitBands;
            level = detectorLevel (channels, usedChannels, i);
        }
        else
        {
            float peak = 0.0f;
            for (int ch = 0; ch < usedChannels; ++ch)
                peak = std::max (peak, std::abs (channels[ch][i]));
            level = peak;
            splittersFresh = false;
        }

        if (keyLevel != nullptr && std::isfinite (keyLevel[i]))
            level = std::max (level, static_cast<double> (keyLevel[i]));

        const double over = (std::isfinite (level) && level > 0.0) ? std::max (0.0, std::log (level) - logCeiling) : 0.0;

        if (over > envelope)
        {
            envelope = over + attackCoefficient * (envelope - over);
        }
        else
        {
            const double reduction = amount * envelope;
            depthAverage = depthCoefficient * depthAverage + (1.0 - depthCoefficient) * reduction;
            const double sustained = std::min (1.0, depthAverage / depthForSlowest);
            const double factor = 1.0 + adaptivity * (slowestReleaseFactor - 1.0) * sustained;
            const double release = std::exp (-1.0 / (releaseSamples * factor));
            envelope = over + release * (envelope - over);
            if (envelope < negligible)
                envelope = 0.0;
        }

        if (! std::isfinite (envelope))
        {
            envelope = 0.0;
            depthAverage = 0.0;
        }

        const double gain = envelope > 0.0 ? std::exp (-amount * envelope) : 1.0;
        lastGain = static_cast<float> (gain);
        if (gains != nullptr)
            gains[i] = gain;

        if (envelope > 0.0)
            for (int ch = 0; ch < usedChannels; ++ch)
                channels[ch][i] = static_cast<float> (channels[ch][i] * gain);
    }
}

} // namespace keel
