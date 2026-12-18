#include "LoudnessAim.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace keel
{

namespace
{
    constexpr double absoluteGate = -70.0;
    const double absoluteGatePower = std::pow (10.0, absoluteGate / 10.0);

    double power (double lufs) noexcept { return std::pow (10.0, lufs / 10.0); }

    /** BS.1770's gated mean power over bins of hops: `hops[b]` hops with summed power
        `power[b] * ratio (b)`, gated at -70 LUFS and then 10 LU under the ungated mean
        (each bin gated on its own mean). 0 if nothing passes. */
    template <std::size_t N, typename Ratio>
    double gatedMean (const std::array<double, N>& hops, const std::array<double, N>& power, Ratio ratio) noexcept
    {
        double sum = 0.0, count = 0.0;
        for (std::size_t b = 0; b < N; ++b)
            if (hops[b] > 0.0 && power[b] * ratio (b) > absoluteGatePower * hops[b])
            {
                sum += power[b] * ratio (b);
                count += hops[b];
            }
        if (count <= 0.0)
            return 0.0;
        const double relative = 0.1 * sum / count;
        sum = count = 0.0;
        for (std::size_t b = 0; b < N; ++b)
            if (hops[b] > 0.0 && power[b] * ratio (b) > std::max (absoluteGatePower, relative) * hops[b])
            {
                sum += power[b] * ratio (b);
                count += hops[b];
            }
        return count > 0.0 ? sum / count : 0.0;
    }
}

void LoudnessAim::setGainRange (double lowestDb, double highestDb) noexcept
{
    lowest = std::min (lowestDb, highestDb);
    highest = std::max (lowestDb, highestDb);
}

void LoudnessAim::reset() noexcept
{
    started = false;
    havePrevious = false;
    historyHops.fill (0.0);
    historyPower.fill (0.0);
    lastError = 0.0;
    settled = atLimit = measured = everSettled = false;
    windowLength = windowHops;
    startWindow();
}

void LoudnessAim::startWindow() noexcept
{
    hopsToSkip = settleHops;
    hopsCounted = 0;
    windowIn.fill (0.0);
    windowOut.fill (0.0);
    windowCount.fill (0.0);
}

double LoudnessAim::predictLift() const noexcept
{
    // Each bin's ratio at the current gain: its own from this window, drawn towards the window's
    // overall ratio by how few hops it holds, or the nearest such bin's where the window didn't reach.
    double sumIn = 0.0, sumOut = 0.0;
    for (int b = 0; b < bins; ++b)
    {
        sumIn += windowIn[static_cast<std::size_t> (b)];
        sumOut += windowOut[static_cast<std::size_t> (b)];
    }
    const double overall = sumIn > 0.0 ? sumOut / sumIn : 0.0;
    constexpr double k = priorHops;
    auto own = [&] (int b)
    {
        const auto i = static_cast<std::size_t> (b);
        const double n = windowCount[i];
        return (n * (windowOut[i] / windowIn[i]) + k * overall) / (n + k);
    };
    std::array<double, bins> ratio {};
    double last = -1.0;
    for (int b = 0; b < bins; ++b) // nearest below (or at)
    {
        if (windowIn[static_cast<std::size_t> (b)] > 0.0)
            last = own (b);
        ratio[static_cast<std::size_t> (b)] = last;
    }
    int lastBin = -1;
    last = -1.0;
    std::array<int, bins> distanceBelow {};
    for (int b = 0, seen = -1; b < bins; ++b)
    {
        if (windowIn[static_cast<std::size_t> (b)] > 0.0)
            seen = b;
        distanceBelow[static_cast<std::size_t> (b)] = seen < 0 ? bins : b - seen;
    }
    for (int b = bins - 1; b >= 0; --b) // nearest above, where it is nearer (ties go below)
    {
        if (windowIn[static_cast<std::size_t> (b)] > 0.0)
        {
            lastBin = b;
            last = own (b);
        }
        if (lastBin >= 0 && lastBin - b < distanceBelow[static_cast<std::size_t> (b)])
            ratio[static_cast<std::size_t> (b)] = last;
    }
    if (lastBin < 0)
        return std::numeric_limits<double>::quiet_NaN();

    const double in = gatedMean (historyHops, historyPower, [] (std::size_t) { return 1.0; });
    const double out = gatedMean (historyHops, historyPower, [&ratio] (std::size_t b) { return ratio[b]; });
    if (in <= 0.0 || out <= 0.0)
        return std::numeric_limits<double>::quiet_NaN();
    return 10.0 * std::log10 (out / in);
}

double LoudnessAim::hop (double inputMomentary, double outputMomentary, double inputIntegrated, double appliedGainDb) noexcept
{
    if (! started)
    {
        started = true;
        requested = std::clamp (appliedGainDb, lowest, highest);
        startWindow();
    }

    // Every hop goes into the history, whatever the gain: the input is metered before it.
    int bin = -1;
    if (std::isfinite (inputMomentary) && inputMomentary > absoluteGate)
    {
        bin = std::clamp (static_cast<int> ((inputMomentary - absoluteGate) / binLu), 0, bins - 1);
        historyHops[static_cast<std::size_t> (bin)] += 1.0;
        historyPower[static_cast<std::size_t> (bin)] += power (inputMomentary);
    }

    // Not (yet) the gain asked for: the user moved Input, or the host hasn't applied
    // the last step. Measure again from whatever is in effect.
    if (std::abs (appliedGainDb - requested) > 0.005)
    {
        if (hopsCounted > 0 || hopsToSkip < settleHops)
            startWindow();
        return requested;
    }

    if (hopsToSkip > 0)
    {
        --hopsToSkip;
        return requested;
    }

    if (bin < 0 || ! std::isfinite (inputIntegrated) || inputIntegrated <= absoluteGate)
        return requested; // silence never counts

    windowIn[static_cast<std::size_t> (bin)] += power (inputMomentary);
    windowOut[static_cast<std::size_t> (bin)] += std::isfinite (outputMomentary) ? power (std::max (outputMomentary, absoluteGate - 30.0)) : 0.0;
    windowCount[static_cast<std::size_t> (bin)] += 1.0;
    if (++hopsCounted < windowLength)
        return requested;

    // A full window: what the chain adds at this gain, against what it needs to add.
    const double lift = predictLift();
    if (! std::isfinite (lift))
    {
        startWindow();
        return requested;
    }
    const double needed = target - inputIntegrated;
    const double error = needed - lift;
    lastError = error;
    measured = true;
    settled = std::abs (error) <= settledLu;
    everSettled = everSettled || settled;
    if (everSettled)
        windowLength = std::min (std::max (2 * windowLength, firstLongWindowHops), longestWindowHops);

    double slope = 1.0;
    if (havePrevious && std::abs (requested - previousGain) > 0.1)
        slope = (lift - previousLift) / (requested - previousGain);
    slope = std::clamp (std::isfinite (slope) ? slope : 1.0, minSlope, 1.0);

    previousGain = requested;
    previousLift = lift;
    havePrevious = true;

    double next = requested;
    if (std::abs (error) > deadbandLu)
        next = requested + std::clamp (error / slope, -maxStepDb, maxStepDb);
    next = std::clamp (next, lowest, highest);
    atLimit = ! settled && ((error > 0.0 && next >= highest) || (error < 0.0 && next <= lowest));

    // Rounded to the Input control's 0.01 dB steps, so the host stores exactly this.
    next = std::round (next * 100.0) / 100.0;
    requested = next;
    startWindow();
    if (std::abs (next - previousGain) < 0.005)
        hopsToSkip = 0; // nothing moved: no need to wait for it to settle
    return requested;
}

} // namespace keel
