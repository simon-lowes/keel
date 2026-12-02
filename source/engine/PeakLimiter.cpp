#include "PeakLimiter.h"

#include <algorithm>
#include <cmath>

namespace keel
{

namespace
{
    // The running box sum is recomputed from its history this often, so rounding
    // can't build up over hours of audio.
    constexpr std::size_t resyncInterval = 1 << 16;

    // A gain this small is silence; keeps the log-domain release finite.
    constexpr double smallestGain = 1.0e-9;
}

void PeakLimiter::Box::prepare (std::size_t maxLength)
{
    capacity = std::max<std::size_t> (maxLength, 1);
    history.assign (capacity, 1.0);
    length = 1;
    reset (1.0);
}

void PeakLimiter::Box::reset (double value) noexcept
{
    std::fill (history.begin(), history.end(), value);
    write = 0;
    sinceResync = 0;
    sum = value * static_cast<double> (length);
}

void PeakLimiter::Box::setLength (std::size_t newLength) noexcept
{
    length = std::clamp<std::size_t> (newLength, 1, capacity);
    resync();
}

void PeakLimiter::Box::resync() noexcept
{
    // The last `length` values written, newest at write - 1.
    double total = 0.0;
    for (std::size_t i = 1; i <= length; ++i)
        total += history[(write + capacity - i) % capacity];
    sum = total;
    sinceResync = 0;
}

double PeakLimiter::Box::process (double value) noexcept
{
    const double leaving = history[(write + capacity - length) % capacity];
    history[write] = value;
    write = (write + 1) % capacity;
    sum += value - leaving;

    if (++sinceResync >= resyncInterval)
        resync();

    return sum / static_cast<double> (length);
}

void PeakLimiter::prepare (double newSampleRate, int numChannels, double lookaheadSeconds, double maxHoldSeconds)
{
    sampleRate = newSampleRate;
    channelCount = std::max (numChannels, 1);
    delaySamples = std::max (1, static_cast<int> (std::lround (lookaheadSeconds * sampleRate)));
    maxHoldSamples = static_cast<std::size_t> (std::max (0.0, std::ceil (maxHoldSeconds * sampleRate)));

    // Each box at most (D + 2) / 2 long, so any two together span at most D + 1.
    maxBoxLength = static_cast<std::size_t> ((delaySamples + 2) / 2);

    minimum.prepare (static_cast<std::size_t> (delaySamples) + 1 + maxHoldSamples);
    box1.prepare (maxBoxLength);
    box2.prepare (maxBoxLength);

    delay.assign (static_cast<std::size_t> (channelCount), std::vector<float> (static_cast<std::size_t> (delaySamples), 0.0f));

    applySettings();
    reset();
}

void PeakLimiter::reset() noexcept
{
    minimum.reset();
    box1.reset (1.0);
    box2.reset (1.0);
    released = 1.0;
    lastGain = 1.0f;
    safetyCatches = 0;
    delayWrite = 0;
    for (auto& line : delay)
        std::fill (line.begin(), line.end(), 0.0f);
}

void PeakLimiter::setSettings (const Settings& newSettings) noexcept
{
    settings = newSettings;
    applySettings();
}

void PeakLimiter::applySettings() noexcept
{
    ceiling = static_cast<float> (std::max (settings.ceiling, 1.0e-6));

    const auto attack = static_cast<std::size_t> (std::max (0.0, std::round (settings.attackSeconds * sampleRate)));
    // The stack of two boxes of length B spans 2B - 1 samples.
    boxLength = std::clamp<std::size_t> ((attack + 2) / 2, 1, maxBoxLength);
    box1.setLength (boxLength);
    box2.setLength (boxLength);

    holdSamples = std::min (maxHoldSamples,
                            static_cast<std::size_t> (std::max (0.0, std::round (settings.holdSeconds * sampleRate))));

    const double releaseSamples = std::max (1.0, settings.releaseSeconds * sampleRate);
    releaseCoefficient = std::exp (-1.0 / releaseSamples);
}

void PeakLimiter::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    process (channels, numChannels, numSamples, nullptr);
}

void PeakLimiter::process (float* const* channels, int numChannels, int numSamples, const float* gainLimit) noexcept
{
    const int used = std::min (numChannels, channelCount);
    const auto window = static_cast<std::size_t> (delaySamples) + 1 + holdSamples;

    for (int i = 0; i < numSamples; ++i)
    {
        // The gain this sample needs, linked across channels.
        float peak = 0.0f;
        for (int ch = 0; ch < used; ++ch)
            peak = std::max (peak, std::abs (channels[ch][i]));

        float needed = peak > ceiling ? ceiling / peak : 1.0f;
        if (gainLimit != nullptr)
            needed = std::min (needed, gainLimit[i]);
        const double held = minimum.push (needed, window);

        // Recover in the log domain (gain^a creeps towards 1), never above the minimum.
        released = std::min (held, std::pow (std::max (released, smallestGain), releaseCoefficient));

        const auto gain = static_cast<float> (box2.process (box1.process (released)));
        lastGain = gain;

        for (int ch = 0; ch < used; ++ch)
        {
            auto& line = delay[static_cast<std::size_t> (ch)];
            const float delayed = line[static_cast<std::size_t> (delayWrite)];
            line[static_cast<std::size_t> (delayWrite)] = channels[ch][i];

            float out = delayed * gain;

            // Last resort only: rounding can put a product one ulp over; more than
            // that would be a bug, so it's counted for the tests.
            if (std::abs (out) > ceiling)
            {
                if (std::abs (out) > ceiling * (1.0f + 1.0e-5f))
                    ++safetyCatches;
                out = std::copysign (ceiling, out);
            }

            channels[ch][i] = out;
        }

        delayWrite = (delayWrite + 1) % delaySamples;
    }
}

} // namespace keel
