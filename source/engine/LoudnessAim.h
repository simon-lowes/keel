#pragma once

namespace keel
{

/** Aim: finds the Input gain at which the master's integrated loudness reaches
    a target (off by default; meter-driven, it only ever moves the Input control).

    The input's integrated loudness, measured before the Input gain, doesn't
    depend on the gain, so the lift the chain must add is known:

        needed = target - input integrated.

    What the chain adds at the current gain is measured, not modelled: over a
    window of 100 ms hops it is the ratio of the master's power to the input's
    (both BS.1770 momentary loudness, so the K-weighting and the integrated
    meter's arithmetic agree),

        lift = 10 log10 (sum of output power / sum of input power),

    with the hops below the absolute gate (-70 LUFS) or more than 20 LU under
    the input's integrated loudness left out, so silence and near-silence
    never count. That is looser than the meter's own 10 LU relative gate on
    purpose: a quiet verse 10 LU under a loud chorus still counts (a tighter
    gate measured the chorus alone and aimed 0.8 LU loud on such a song). The
    power sum is what integrated loudness averages, so a lift measured this
    way adds to the input's integrated loudness directly.

    Limiting makes the lift grow more slowly than the gain (the slope is between
    0 and 1). Each step moves the gain by error / slope, with the slope taken
    from the last two windows and held within [minSlope, 1]: since the true
    slope is never above 1, a step never more than doubles the remaining
    error's size with the opposite sign, so the gain always closes in. After
    each move the first settleHops hops are skipped (the momentary window and
    the chain's latency still hold the old gain).

    Music isn't steady: a quiet verse gets more lift than a loud chorus, and a
    2 s window would chase each section. So once a window lands within
    settledLu, the next is 16 s and every later one twice as long as the one
    before, up to 64 s: the first answer comes within seconds, and from then
    on the gain only moves for what holds over whole sections, as integrated
    loudness does.

    If the gain is changed from outside (the user moved Input), the window
    starts again from the new gain. Real-time safe: no allocation, plain
    arithmetic per hop.
*/
class LoudnessAim
{
public:
    static constexpr double hopSeconds = 0.1;
    static constexpr int settleHops = 5;     // 0.5 s: the 0.4 s momentary window plus latency
    static constexpr int windowHops = 20;    // 2 s of gated hops per measurement at first
    static constexpr int firstLongWindowHops = 160; // 16 s: the window once first on target
    static constexpr int longestWindowHops = 640;   // 64 s: as long as it grows
    static constexpr double minSlope = 0.55; // > 0.5, so a step can't overshoot by the full error
    static constexpr double maxStepDb = 6.0;
    static constexpr double settledLu = 0.25; // reported as settled within this
    static constexpr double deadbandLu = 0.1; // no step for an error this small

    void setTarget (double lufs) noexcept { target = lufs; }
    double getTarget() const noexcept { return target; }

    /** The Input control's range, in dB. */
    void setGainRange (double lowestDb, double highestDb) noexcept;

    /** Forgets everything; the next hop starts from the gain it's given. */
    void reset() noexcept;

    /** Call once per 100 ms of audio with the input's momentary loudness (before
        the Input gain), the master's, the input's integrated loudness (before the
        gain), all in LUFS (anything below -70 counts as silence), and the Input
        gain in effect, in dB. Returns the Input gain to use from now on, in dB. */
    double hop (double inputMomentary, double outputMomentary, double inputIntegrated, double appliedGainDb) noexcept;

    /** The gain asked for (dB); appliedGainDb until the first step. */
    double getGainDb() const noexcept { return requested; }

    /** needed - lift at the last full window (LU; positive: still too quiet). */
    double getErrorLu() const noexcept { return lastError; }

    /** True once a window has landed within settledLu of the target. */
    bool isSettled() const noexcept { return settled; }

    /** True when the target needs more (or less) gain than the range allows. */
    bool isAtLimit() const noexcept { return atLimit; }

    /** True once a full window has been measured. */
    bool hasMeasured() const noexcept { return measured; }

private:
    void startWindow() noexcept;

    double target = -14.0, lowest = 0.0, highest = 24.0;
    double requested = 0.0;
    bool started = false;

    int hopsToSkip = 0, hopsCounted = 0, windowLength = windowHops;
    bool everSettled = false;
    double inputPower = 0.0, outputPower = 0.0;

    bool havePrevious = false;
    double previousGain = 0.0, previousLift = 0.0;

    double lastError = 0.0;
    bool settled = false, atLimit = false, measured = false;
};

} // namespace keel
