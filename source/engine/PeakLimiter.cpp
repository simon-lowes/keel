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

    // Low-end hold: the band the bass period is measured in, how much of the
    // signal it has to be before it counts, and how fast the envelopes forget.
    constexpr double bassCutoffHz = 180.0;
    constexpr double bassShareThreshold = 0.3;
    constexpr double envelopeSeconds = 0.05;
    constexpr double crossingHysteresis = 0.1; // of the bass envelope

    // Adaptive release: reduction is averaged over this long, and at this depth
    // (6 dB, in nepers) or more the release is at its slowest.
    constexpr double depthAverageSeconds = 1.0;
    constexpr double depthForSlowest = 0.6907755278982137;
    constexpr double slowestReleaseFactor = 5.0;
}

void PeakLimiter::LowPass::setCutoff (double hz, double rate) noexcept
{
    g = std::tan (3.141592653589793 * std::min (hz, 0.45 * rate) / rate);
}

double PeakLimiter::LowPass::process (double x) noexcept
{
    // Zavalishin, "The Art of VA Filter Design", 2-pole SVF.
    const double high = (x - (k + g) * s1 - s2) / (1.0 + g * (g + k));
    const double band = g * high + s1;
    s1 = g * high + band;
    const double low = g * band + s2;
    s2 = g * band + low;
    return low;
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

    bassFilter1.setCutoff (bassCutoffHz, sampleRate);
    bassFilter2.setCutoff (bassCutoffHz, sampleRate);
    envelopeDecay = std::exp (-1.0 / (envelopeSeconds * sampleRate));
    depthCoefficient = std::exp (-1.0 / (depthAverageSeconds * sampleRate));
    // Anything slower than the longest hold can't be bridged anyway.
    maxBassPeriod = std::max<std::size_t> (maxHoldSamples, 1);

    applySettings();
    reset();
}

void PeakLimiter::reset() noexcept
{
    minimum.reset();
    box1.reset (1.0);
    box2.reset (1.0);
    logReleased = 0.0;
    depthAverage = 0.0;
    lastGain = 1.0f;
    bassFilter1.reset();
    bassFilter2.reset();
    bassEnvelope = fullEnvelope = 0.0;
    bassPositive = haveUpCrossing = false;
    sampleCounter = lastUpCrossing = bassPeriod = currentHold = 0;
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

    releaseSamples = std::max (1.0, settings.releaseSeconds * sampleRate);
}

std::size_t PeakLimiter::lowEndHoldFor (float linkedPeak, double mono) noexcept
{
    const double bass = bassFilter2.process (bassFilter1.process (mono));
    const double bassLevel = std::abs (bass);
    bassEnvelope = std::max (bassLevel, bassEnvelope * envelopeDecay);
    fullEnvelope = std::max (static_cast<double> (linkedPeak), fullEnvelope * envelopeDecay);

    // Upward zero crossings with hysteresis; the gap between two is the period.
    const double threshold = crossingHysteresis * bassEnvelope;
    if (bassPositive)
    {
        if (bass < -threshold)
            bassPositive = false;
    }
    else if (bass > threshold && bassEnvelope > 0.0)
    {
        bassPositive = true;
        if (haveUpCrossing)
        {
            const auto gap = sampleCounter - lastUpCrossing;
            bassPeriod = gap <= maxBassPeriod ? gap : 0;
        }
        lastUpCrossing = sampleCounter;
        haveUpCrossing = true;
    }

    // No crossing for longer than a usable period: there's no bass to hold for.
    if (haveUpCrossing && sampleCounter - lastUpCrossing > maxBassPeriod)
        bassPeriod = 0;

    ++sampleCounter;

    if (bassPeriod == 0 || bassEnvelope < bassShareThreshold * fullEnvelope)
        return 0;

    return static_cast<std::size_t> (std::lround (settings.lowEndHold * static_cast<double> (bassPeriod)));
}

void PeakLimiter::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    process (channels, numChannels, numSamples, nullptr);
}

void PeakLimiter::process (float* const* channels, int numChannels, int numSamples, const float* gainLimit) noexcept
{
    const int used = std::min (numChannels, channelCount);
    const bool lowEnd = settings.lowEndHold > 0.0;
    const double adaptivity = std::clamp (settings.releaseAdaptivity, 0.0, 1.0);
    const double fixedReleaseCoefficient = std::exp (-1.0 / releaseSamples);

    for (int i = 0; i < numSamples; ++i)
    {
        // The gain this sample needs, linked across channels.
        float peak = 0.0f;
        double sum = 0.0;
        for (int ch = 0; ch < used; ++ch)
        {
            peak = std::max (peak, std::abs (channels[ch][i]));
            sum += channels[ch][i];
        }

        std::size_t hold = holdSamples;
        if (lowEnd)
            hold = std::min (maxHoldSamples, std::max (hold, lowEndHoldFor (peak, sum / std::max (used, 1))));
        currentHold = hold;

        float needed = peak > ceiling ? ceiling / peak : 1.0f;
        if (gainLimit != nullptr)
            needed = std::min (needed, gainLimit[i]);
        const double held = minimum.push (needed, static_cast<std::size_t> (delaySamples) + 1 + hold);

        // Recover in the log domain (log gain shrinks towards 0), never above the minimum.
        double coefficient = fixedReleaseCoefficient;
        if (adaptivity > 0.0)
        {
            depthAverage = depthCoefficient * depthAverage - (1.0 - depthCoefficient) * logReleased;
            const double sustained = std::min (1.0, depthAverage / depthForSlowest);
            const double factor = 1.0 + adaptivity * (slowestReleaseFactor - 1.0) * sustained;
            coefficient = std::exp (-1.0 / (releaseSamples * factor));
        }
        logReleased = std::min (std::log (std::max (held, smallestGain)), logReleased * coefficient);
        // min() again: exp(log(x)) can round a hair above x.
        const double released = std::min (held, std::exp (logReleased));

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
