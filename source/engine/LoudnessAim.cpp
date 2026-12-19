#include "LoudnessAim.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace keel
{

namespace
{
    constexpr double absoluteGate = -70.0;
    constexpr double integratedRelativeGate = 10.0; // BS.1770's, for the predicted master
    constexpr double countingGate = 20.0; // looser, for which hops measure the chain: quiet sections still count
    constexpr double slopeSpanLu = 6.0;   // the top this many dB of drives set the slope above them
    constexpr double minSlopeSpanLu = 1.5;

    double power (double lufs) noexcept { return std::pow (10.0, lufs / 10.0); }
    double lufs (double p) noexcept { return 10.0 * std::log10 (p); }

    template <std::size_t n>
    int binOf (double loudness) noexcept
    {
        const double x = std::floor ((loudness - LoudnessAim::lowestLufs) / LoudnessAim::binLu);
        return static_cast<int> (std::clamp (x, 0.0, static_cast<double> (n - 1)));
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
    lastError = 0.0;
    settled = atLimit = measured = false;
    input.fill ({});
    drive.fill ({});
    curvePoints = 0;
    topSlope = 1.0;
    startWindow();
}

void LoudnessAim::startWindow() noexcept
{
    hopsToSkip = settleHops;
    hopsCounted = 0;
}

void LoudnessAim::buildCurve() noexcept
{
    curvePoints = 0;
    for (const auto& b : drive)
        if (b.hops > 0.0)
        {
            curveDrive[static_cast<std::size_t> (curvePoints)] = lufs (b.power / b.hops);
            curveChange[static_cast<std::size_t> (curvePoints)] = lufs (b.outputPower / b.power);
            ++curvePoints;
        }

    topSlope = 1.0;
    if (curvePoints < 2)
        return;
    const double top = curveDrive[static_cast<std::size_t> (curvePoints - 1)];
    double n = 0.0, sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0, bottom = top;
    for (int i = curvePoints - 1; i >= 0 && curveDrive[static_cast<std::size_t> (i)] >= top - slopeSpanLu; --i)
    {
        const double x = curveDrive[static_cast<std::size_t> (i)] - top;
        const double y = x + curveChange[static_cast<std::size_t> (i)]; // the master, relative
        n += 1.0;
        sx += x;
        sy += y;
        sxx += x * x;
        sxy += x * y;
        bottom = x + top;
    }
    if (top - bottom < minSlopeSpanLu)
        return;
    const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
    topSlope = std::clamp (std::isfinite (slope) ? slope : 1.0, 0.0, 1.0);
}

double LoudnessAim::changeAt (double d) const noexcept
{
    if (curvePoints == 0)
        return 0.0;
    const auto last = static_cast<std::size_t> (curvePoints - 1);
    if (d <= curveDrive[0])
        return curveChange[0];
    if (d >= curveDrive[last])
        return curveChange[last] + (topSlope - 1.0) * (d - curveDrive[last]);

    const auto end = curveDrive.begin() + curvePoints;
    const auto upper = static_cast<std::size_t> (std::upper_bound (curveDrive.begin(), end, d) - curveDrive.begin());
    const auto lower = upper - 1;
    const double t = (d - curveDrive[lower]) / (curveDrive[upper] - curveDrive[lower]);
    return curveChange[lower] + t * (curveChange[upper] - curveChange[lower]);
}

double LoudnessAim::predict (double gainDb) const noexcept
{
    // Each input bin's hops, pushed by gainDb through the chain as the drive curve has it.
    std::array<double, inputBins> level {}, outPower {};
    double hops = 0.0, total = 0.0;
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        const auto& b = input[i];
        level[i] = -1.0e9;
        if (b.hops <= 0.0)
            continue;
        const double driven = lufs (b.power / b.hops) + gainDb;
        const double change = changeAt (driven);
        level[i] = driven + change;
        outPower[i] = b.power * power (gainDb + change);
        if (level[i] > absoluteGate)
        {
            hops += b.hops;
            total += outPower[i];
        }
    }
    if (hops <= 0.0)
        return -std::numeric_limits<double>::infinity();

    const double relative = lufs (total / hops) - integratedRelativeGate;
    hops = total = 0.0;
    for (std::size_t i = 0; i < input.size(); ++i)
        if (level[i] > absoluteGate && level[i] > relative)
        {
            hops += input[i].hops;
            total += outPower[i];
        }
    return hops > 0.0 ? lufs (total / hops) : -std::numeric_limits<double>::infinity();
}

double LoudnessAim::hop (double inputMomentary, double outputMomentary, double inputIntegrated, double appliedGainDb) noexcept KEEL_NONBLOCKING
{
    if (! started)
    {
        started = true;
        requested = std::clamp (appliedGainDb, lowest, highest);
        startWindow();
    }

    // What the song does doesn't depend on the gain: every audible hop counts.
    if (std::isfinite (inputMomentary) && inputMomentary > absoluteGate)
    {
        auto& b = input[static_cast<std::size_t> (binOf<inputBins> (inputMomentary))];
        b.hops += 1.0;
        b.power += power (inputMomentary);
    }

    // Not (yet) the gain asked for: the user moved Input, or the host hasn't applied
    // the last step. The master still carries the old gain for a while.
    if (std::abs (appliedGainDb - requested) > 0.005)
    {
        hopsToSkip = settleHops;
        return requested;
    }

    if (hopsToSkip > 0)
    {
        --hopsToSkip;
        return requested;
    }

    const bool audible = std::isfinite (inputMomentary) && std::isfinite (outputMomentary) && std::isfinite (inputIntegrated)
                         && inputMomentary > absoluteGate && inputIntegrated > absoluteGate
                         && inputMomentary > inputIntegrated - countingGate;
    if (! audible)
        return requested;

    const double driven = inputMomentary + appliedGainDb;
    auto& b = drive[static_cast<std::size_t> (binOf<driveBins> (driven))];
    b.hops += 1.0;
    b.power += power (driven);
    b.outputPower += power (std::max (outputMomentary, absoluteGate - 30.0));
    if (++hopsCounted < windowHops)
        return requested;

    // A full window: solve for the gain over everything heard so far.
    buildCurve();
    const double error = target - predict (requested);
    lastError = error;
    measured = true;
    settled = std::abs (error) <= settledLu;

    double low = lowest, high = highest;
    double solution;
    if (predict (high) < target)
        solution = high;
    else if (predict (low) > target)
        solution = low;
    else
    {
        while (high - low > 0.005)
        {
            const double middle = 0.5 * (low + high);
            (predict (middle) < target ? low : high) = middle;
        }
        solution = 0.5 * (low + high);
    }

    const double previous = requested;
    double next = requested;
    if (std::abs (error) > deadbandLu)
        next = std::clamp (solution, requested - maxStepDb, requested + maxStepDb);
    next = std::clamp (next, lowest, highest);
    atLimit = ! settled && ((error > 0.0 && next >= highest) || (error < 0.0 && next <= lowest));

    // Rounded to the Input control's 0.01 dB steps, so the host stores exactly this.
    next = std::round (next * 100.0) / 100.0;
    requested = next;
    startWindow();
    if (std::abs (next - previous) < 0.005)
        hopsToSkip = 0; // nothing moved: no need to wait for it to settle
    return requested;
}

} // namespace keel
