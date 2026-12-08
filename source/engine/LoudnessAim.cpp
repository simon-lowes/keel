#include "LoudnessAim.h"

#include <algorithm>
#include <cmath>

namespace keel
{

namespace
{
    constexpr double absoluteGate = -70.0;
    constexpr double relativeGate = 20.0; // looser than BS.1770's, so quiet sections still count; silence never does

    double power (double lufs) noexcept { return std::pow (10.0, lufs / 10.0); }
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
    lastError = 0.0;
    settled = atLimit = measured = everSettled = false;
    windowLength = windowHops;
    startWindow();
}

void LoudnessAim::startWindow() noexcept
{
    hopsToSkip = settleHops;
    hopsCounted = 0;
    inputPower = outputPower = 0.0;
}

double LoudnessAim::hop (double inputMomentary, double outputMomentary, double inputIntegrated, double appliedGainDb) noexcept
{
    if (! started)
    {
        started = true;
        requested = std::clamp (appliedGainDb, lowest, highest);
        startWindow();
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

    const bool audible = std::isfinite (inputMomentary) && std::isfinite (outputMomentary) && std::isfinite (inputIntegrated)
                         && inputMomentary > absoluteGate && inputIntegrated > absoluteGate
                         && inputMomentary > inputIntegrated - relativeGate;
    if (! audible)
        return requested;

    inputPower += power (inputMomentary);
    outputPower += power (std::max (outputMomentary, absoluteGate - 30.0));
    if (++hopsCounted < windowLength)
        return requested;

    // A full window: what the chain adds at this gain, against what it needs to add.
    const double lift = 10.0 * std::log10 (outputPower / inputPower);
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
