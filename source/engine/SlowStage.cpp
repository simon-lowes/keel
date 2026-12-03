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
    sampleRate = newSampleRate;
    depthCoefficient = std::exp (-1.0 / (depthAverageSeconds * sampleRate));
    applySettings();
    reset();
}

void SlowStage::reset() noexcept
{
    envelope = 0.0;
    depthAverage = 0.0;
    lastGain = 1.0f;
}

void SlowStage::setSettings (const Settings& newSettings) noexcept
{
    settings = newSettings;
    applySettings();
}

void SlowStage::applySettings() noexcept
{
    logCeiling = std::log (std::max (settings.ceiling, 1.0e-6));
    attackCoefficient = std::exp (-1.0 / std::max (1.0, settings.attackSeconds * sampleRate));
    releaseSamples = std::max (1.0, settings.releaseSeconds * sampleRate);
}

void SlowStage::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    const double amount = std::clamp (settings.amount, 0.0, 1.0);
    if (amount <= 0.0)
    {
        reset();
        return;
    }

    const double adaptivity = std::clamp (settings.releaseAdaptivity, 0.0, 1.0);

    for (int i = 0; i < numSamples; ++i)
    {
        float peak = 0.0f;
        for (int ch = 0; ch < numChannels; ++ch)
            peak = std::max (peak, std::abs (channels[ch][i]));

        const double over = peak > 0.0f ? std::max (0.0, std::log (static_cast<double> (peak)) - logCeiling) : 0.0;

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

        const double gain = envelope > 0.0 ? std::exp (-amount * envelope) : 1.0;
        lastGain = static_cast<float> (gain);

        if (envelope > 0.0)
            for (int ch = 0; ch < numChannels; ++ch)
                channels[ch][i] = static_cast<float> (channels[ch][i] * gain);
    }
}

} // namespace keel
