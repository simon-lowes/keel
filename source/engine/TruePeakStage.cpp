#include "TruePeakStage.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace keel
{

double TruePeakStage::marginFor (int detectFactor) noexcept
{
    if (detectFactor <= 1)
        return 1.0;

    const double sigma = 2.0 * std::numbers::pi * bandwidth;
    // A hair more for the kernel's finite stopband (100 dB: well under 0.001 dB).
    return std::cos (sigma / (2.0 * detectFactor)) * (1.0 - 1.0e-4);
}

void TruePeakStage::prepare (double sampleRate, int numChannels, int maxBlockSize, int detectFactor, double maxHoldSeconds)
{
    factor = std::max (detectFactor, 1);
    channelCount = std::max (numChannels, 1);
    maxBlock = std::max (maxBlockSize, 1);
    margin = marginFor (factor);

    if (factor > 1)
    {
        detector.prepare (channelCount, factor, tapsPerPhase, attenuationDb);
        detectorDelay = detector.getLatencySamples();
        spread = spreadSamples;
    }
    else
    {
        detectorDelay = 0;
        spread = 0;
    }

    spreadMinimum.prepare (static_cast<std::size_t> (2 * spread + 1));
    delayLength = detectorDelay + spread;
    delay.assign (static_cast<std::size_t> (channelCount), std::vector<float> (static_cast<std::size_t> (std::max (delayLength, 1)), 0.0f));
    gainLimit.assign (static_cast<std::size_t> (maxBlock), 1.0f);

    limiter.prepare (sampleRate, channelCount, lookaheadSeconds, maxHoldSeconds);
    setCeiling (ceiling);
    reset();
}

void TruePeakStage::reset() noexcept
{
    detector.reset();
    spreadMinimum.reset();
    limiter.reset();
    for (auto& line : delay)
        std::fill (line.begin(), line.end(), 0.0f);
    delayWrite = 0;
}

void TruePeakStage::setCeiling (double linearCeiling) noexcept
{
    ceiling = std::max (linearCeiling, 1.0e-6);
    applyLimiterSettings();
}

void TruePeakStage::setLowEndHold (double amount) noexcept
{
    lowEndHold = amount;
    applyLimiterSettings();
}

void TruePeakStage::applyLimiterSettings() noexcept
{
    PeakLimiter::Settings settings;
    settings.ceiling = ceiling;
    settings.attackSeconds = lookaheadSeconds;
    settings.holdSeconds = 0.0;
    settings.releaseSeconds = releaseSeconds;
    settings.lowEndHold = lowEndHold;
    limiter.setSettings (settings);
}

int TruePeakStage::getLatencySamples() const noexcept
{
    return delayLength + limiter.getLatencySamples();
}

void TruePeakStage::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    const int used = std::min (numChannels, channelCount);

    if (factor <= 1)
    {
        limiter.process (channels, used, numSamples);
        return;
    }

    const auto target = static_cast<float> (ceiling * margin);
    const auto window = static_cast<std::size_t> (2 * spread);

    for (int start = 0; start < numSamples; start += maxBlock)
    {
        const int count = std::min (maxBlock, numSamples - start);

        for (int i = 0; i < count; ++i)
        {
            const int n = start + i;
            float peak = 0.0f;
            for (int ch = 0; ch < used; ++ch)
            {
                const float x = channels[ch][n];
                peak = std::max (peak, detector.push (ch, x));

                // The audio lines up with the middle of the spread window.
                auto& line = delay[static_cast<std::size_t> (ch)];
                channels[ch][n] = line[static_cast<std::size_t> (delayWrite)];
                line[static_cast<std::size_t> (delayWrite)] = x;
            }
            delayWrite = (delayWrite + 1) % delayLength;

            const float needed = peak > target ? target / peak : 1.0f;
            gainLimit[static_cast<std::size_t> (i)] = spreadMinimum.push (needed, window);
        }

        float* pointers[16];
        const int pointerCount = std::min (used, 16);
        for (int ch = 0; ch < pointerCount; ++ch)
            pointers[ch] = channels[ch] + start;
        limiter.process (pointers, pointerCount, count, gainLimit.data());
    }
}

} // namespace keel
