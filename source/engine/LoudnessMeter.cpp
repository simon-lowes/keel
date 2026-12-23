#include "LoudnessMeter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace keel
{

namespace
{
    constexpr double negativeInfinity = -std::numeric_limits<double>::infinity();

    double toDb (double linear) noexcept
    {
        return linear > 0.0 ? 20.0 * std::log10 (linear) : negativeInfinity;
    }
}

std::array<LoudnessMeter::Biquad, 2> LoudnessMeter::kWeighting (double sampleRate) noexcept
{
    // Analogue prototypes of the BS.1770 filters, fitted to the standard's 48 kHz
    // coefficients (the published values; see the tests).
    const double safeRate = (std::isfinite (sampleRate) && sampleRate >= 8000.0) ? std::min (sampleRate, 768000.0) : 48000.0;
    std::array<Biquad, 2> result {};

    {
        // Stage 1: high shelf, about +4 dB above 2 kHz (the head's acoustic effect).
        const double f0 = 1681.974450955533, gainDb = 3.999843853973347, q = 0.7071752369554196;
        const double k = std::tan (std::numbers::pi * std::min (f0, 0.45 * safeRate) / safeRate);
        const double vh = std::pow (10.0, gainDb / 20.0);
        const double vb = std::pow (vh, 0.4996667741545416);
        const double a0 = 1.0 + k / q + k * k;
        result[0].b0 = (vh + vb * k / q + k * k) / a0;
        result[0].b1 = 2.0 * (k * k - vh) / a0;
        result[0].b2 = (vh - vb * k / q + k * k) / a0;
        result[0].a1 = 2.0 * (k * k - 1.0) / a0;
        result[0].a2 = (1.0 - k / q + k * k) / a0;
    }
    {
        // Stage 2: the RLB high-pass at about 38 Hz.
        const double f0 = 38.13547087602444, q = 0.5003270373238773;
        const double k = std::tan (std::numbers::pi * std::min (f0, 0.45 * safeRate) / safeRate);
        const double a0 = 1.0 + k / q + k * k;
        result[1].b0 = 1.0;
        result[1].b1 = -2.0;
        result[1].b2 = 1.0;
        result[1].a1 = 2.0 * (k * k - 1.0) / a0;
        result[1].a2 = (1.0 - k / q + k * k) / a0;
    }

    return result;
}

//==============================================================================
void LoudnessMeter::Histogram::prepare()
{
    counts.assign (numBins, 0);
    power.assign (numBins, 0.0);
}

void LoudnessMeter::Histogram::clear() noexcept
{
    std::fill (counts.begin(), counts.end(), 0);
    std::fill (power.begin(), power.end(), 0.0);
}

void LoudnessMeter::Histogram::add (double loudness, double meanPower) noexcept
{
    if (! std::isfinite (loudness) || ! std::isfinite (meanPower) || ! (loudness > lowestBin)) // the absolute gate (also drops silence)
        return;
    const double scaled = std::floor ((loudness - lowestBin) / binWidth);
    const auto bin = static_cast<std::size_t> (std::clamp (scaled, 0.0, static_cast<double> (numBins - 1)));
    ++counts[bin];
    power[bin] += meanPower;
}

double LoudnessMeter::toLoudness (double meanPower) noexcept
{
    return std::isfinite (meanPower) && meanPower > 0.0 ? -0.691 + 10.0 * std::log10 (meanPower) : negativeInfinity;
}

//==============================================================================
void LoudnessMeter::prepare (double sampleRate, int numChannels)
{
    if (! std::isfinite (sampleRate) || sampleRate < 8000.0)
        sampleRate = 48000.0;
    else
        sampleRate = std::min (sampleRate, 768000.0);

    channelCount = std::max (numChannels, 1);
    hopLength = static_cast<std::size_t> (std::max (1L, std::lround (0.1 * sampleRate)));
    stepLength = static_cast<std::size_t> (std::max (1L, std::lround (0.01 * sampleRate)));
    coefficients = kWeighting (sampleRate);
    state.assign (static_cast<std::size_t> (channelCount), {});
    weights.assign (static_cast<std::size_t> (channelCount), 1.0);
    blocks.prepare();
    shortTermValues.prepare();
    truePeakDetector.prepare (channelCount, 4, 24, 60.0);
    reset();
}

void LoudnessMeter::setChannelWeight (int channel, double weight) noexcept
{
    if (channel >= 0 && channel < channelCount)
        weights[static_cast<std::size_t> (channel)] = (std::isfinite (weight) && weight >= 0.0) ? weight : 0.0;
}

void LoudnessMeter::reset() noexcept
{
    for (auto& s : state)
        s.fill (0.0);
    hopEnergy.fill (0.0);
    hopWrite = 0;
    hopsDone = 0;
    samplesInHop = 0;
    currentEnergy = 0.0;
    stepEnergy.fill (0.0);
    stepWrite = 0;
    samplesInStep = 0;
    currentStepEnergy = 0.0;
    momentary = shortTerm = negativeInfinity;
    truePeakDetector.reset();
    resetIntegrated();
}

void LoudnessMeter::clearAudio() noexcept
{
    for (auto& s : state)
        s.fill (0.0);
    truePeakDetector.reset();
}

void LoudnessMeter::resetIntegrated() noexcept
{
    blocks.clear();
    shortTermValues.clear();
    integrated = negativeInfinity;
    loudnessRange = 0.0;
    maxMomentary = maxShortTerm = negativeInfinity;
    truePeak = samplePeak = 0.0f;
}

void LoudnessMeter::process (const float* const* channels, int numChannels, int numSamples) noexcept
{
    if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
        return;

    const int used = std::min (numChannels, channelCount);
    const auto& s1 = coefficients[0];
    const auto& s2 = coefficients[1];

    for (int i = 0; i < numSamples; ++i)
    {
        double energy = 0.0;
        for (int ch = 0; ch < used; ++ch)
        {
            const float raw = channels[ch][i];
            const float x = std::isfinite (raw) ? raw : 0.0f;
            auto& z = state[static_cast<std::size_t> (ch)];

            // Two transposed direct-form II biquads.
            const double y1 = s1.b0 * x + z[0];
            z[0] = s1.b1 * x - s1.a1 * y1 + z[1];
            z[1] = s1.b2 * x - s1.a2 * y1;

            const double y2 = s2.b0 * y1 + z[2];
            z[2] = s2.b1 * y1 - s2.a1 * y2 + z[3];
            z[3] = s2.b2 * y1 - s2.a2 * y2;

            if (std::isfinite (y2))
            {
                energy += weights[static_cast<std::size_t> (ch)] * y2 * y2;
            }
            else
            {
                z.fill (0.0);
            }

            samplePeak = std::max (samplePeak, std::abs (x));
            truePeak = std::max (truePeak, truePeakDetector.push (ch, x));
        }

        currentEnergy += energy;
        currentStepEnergy += energy;
        if (++samplesInStep == stepLength)
            finishStep();
        if (++samplesInHop == hopLength)
            finishHop();
    }
}

void LoudnessMeter::finishHop() noexcept
{
    hopEnergy[hopWrite] = currentEnergy;
    hopWrite = (hopWrite + 1) % hopEnergy.size();
    currentEnergy = 0.0;
    samplesInHop = 0;
    ++hopsDone;

    const auto hop = static_cast<double> (hopLength);
    auto sumOfLast = [this] (std::size_t count)
    {
        double sum = 0.0;
        for (std::size_t k = 1; k <= count; ++k)
            sum += hopEnergy[(hopWrite + hopEnergy.size() - k) % hopEnergy.size()];
        return sum;
    };

    // Before a window has filled, the missing part counts as silence.
    const double momentaryPower = sumOfLast (4) / (4.0 * hop);
    const double shortTermPower = sumOfLast (30) / (30.0 * hop);
    momentary = toLoudness (momentaryPower);
    shortTerm = toLoudness (shortTermPower);

    // Gating blocks: 400 ms, overlapping by 75 %; short-term values every 100 ms.
    if (hopsDone >= 4)
        blocks.add (momentary, momentaryPower);
    if (hopsDone >= 30)
        shortTermValues.add (shortTerm, shortTermPower);

    integrated = computeIntegrated();
    loudnessRange = computeLoudnessRange();
}

void LoudnessMeter::finishStep() noexcept
{
    stepEnergy[stepWrite] = currentStepEnergy;
    stepWrite = (stepWrite + 1) % stepEnergy.size();
    currentStepEnergy = 0.0;
    samplesInStep = 0;

    // Summed afresh each step (no running total to drift); before a window has
    // filled, the missing part counts as silence, as for the 100 ms readings.
    double momentarySum = 0.0, shortTermSum = 0.0;
    for (std::size_t k = 1; k <= stepsPerShortTerm; ++k)
    {
        const double e = stepEnergy[(stepWrite + stepEnergy.size() - k) % stepEnergy.size()];
        shortTermSum += e;
        if (k == stepsPerMomentary)
            momentarySum = shortTermSum;
    }
    const auto step = static_cast<double> (stepLength);
    maxMomentary = std::max (maxMomentary, toLoudness (momentarySum / (static_cast<double> (stepsPerMomentary) * step)));
    maxShortTerm = std::max (maxShortTerm, toLoudness (shortTermSum / (static_cast<double> (stepsPerShortTerm) * step)));
}

double LoudnessMeter::computeIntegrated() const noexcept
{
    std::uint64_t count = 0;
    double power = 0.0;
    for (int b = 0; b < numBins; ++b)
    {
        count += blocks.counts[static_cast<std::size_t> (b)];
        power += blocks.power[static_cast<std::size_t> (b)];
    }
    if (count == 0)
        return negativeInfinity;

    const double relativeGate = toLoudness (power / static_cast<double> (count)) - 10.0;

    count = 0;
    power = 0.0;
    for (int b = 0; b < numBins; ++b)
    {
        const double centre = lowestBin + (b + 0.5) * binWidth;
        if (centre > relativeGate)
        {
            count += blocks.counts[static_cast<std::size_t> (b)];
            power += blocks.power[static_cast<std::size_t> (b)];
        }
    }
    return count > 0 ? toLoudness (power / static_cast<double> (count)) : negativeInfinity;
}

double LoudnessMeter::computeLoudnessRange() const noexcept
{
    std::uint64_t count = 0;
    double power = 0.0;
    for (int b = 0; b < numBins; ++b)
    {
        count += shortTermValues.counts[static_cast<std::size_t> (b)];
        power += shortTermValues.power[static_cast<std::size_t> (b)];
    }
    if (count == 0)
        return 0.0;

    const double relativeGate = toLoudness (power / static_cast<double> (count)) - 20.0;

    int firstBin = 0;
    std::uint64_t gatedCount = 0;
    for (int b = 0; b < numBins; ++b)
    {
        const double centre = lowestBin + (b + 0.5) * binWidth;
        if (centre > relativeGate)
            gatedCount += shortTermValues.counts[static_cast<std::size_t> (b)];
        else
            firstBin = b + 1;
    }
    if (gatedCount == 0)
        return 0.0;

    // Nearest-rank percentiles over the gated values.
    auto percentile = [&] (double fraction)
    {
        const auto rank = static_cast<std::uint64_t> (std::ceil (fraction * static_cast<double> (gatedCount)));
        std::uint64_t seen = 0;
        for (int b = firstBin; b < numBins; ++b)
        {
            seen += shortTermValues.counts[static_cast<std::size_t> (b)];
            if (seen >= std::max<std::uint64_t> (rank, 1))
                return lowestBin + (b + 0.5) * binWidth;
        }
        return highestBin;
    };

    return percentile (0.95) - percentile (0.10);
}

double LoudnessMeter::getTruePeakDb() const noexcept { return toDb (truePeak); }
double LoudnessMeter::getSamplePeakDb() const noexcept { return toDb (samplePeak); }

} // namespace keel
