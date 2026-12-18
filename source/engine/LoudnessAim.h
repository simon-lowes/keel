#pragma once

#include <array>

namespace keel
{

/** Aim: finds the Input gain at which the master's integrated loudness reaches
    a target (off by default; meter-driven, it only ever moves the Input control).

    The input's integrated loudness, measured before the Input gain, doesn't
    depend on the gain, so the lift the chain must add is known:

        needed = target - input integrated.

    What the chain adds at the current gain is measured, not modelled, and
    measured per input level: every 100 ms hop is sorted by the input's
    momentary loudness (before the gain) into 0.5 LU bins. Over a window of
    hops at the current gain each bin gets the ratio of the master's power to
    the input's (both BS.1770 momentary loudness, so the K-weighting and the
    integrated meter's arithmetic agree), drawn towards the whole window's
    ratio by how few hops it holds: a bin of n hops weighs its own ratio n
    against the window's priorHops. A 2 s window meets most levels of a busy
    loop once or twice, and one hop's ratio also carries what the hops before
    it did to the limiter's gain; taken alone, those ratios left a deeply
    limited drum loop 0.19 LU short. Aim also keeps, for every hop since
    it was reset, how many fell in each bin and their summed input power. The
    master the current gain would give over that whole history is then each
    bin's input power times its ratio (a bin the window didn't reach takes the
    nearest bin's), gated as BS.1770 gates integrated loudness (-70 LUFS, then
    10 LU under the ungated level), and the lift is that against the history's
    own gated input loudness:

        lift = master integrated (predicted) - input integrated (history).

    A limiter lifts loud passages less than quiet ones, and how much less
    depends mostly on level. So a window that holds only part of a song (a
    chorus without its verse, a 64 s window on a 72 s song) no longer stands in
    for the whole of it: each level counts as often as the song has played it.
    (One power ratio over the window, as Aim first measured, aimed 0.27 LU loud
    on the report's verse-and-chorus song; per level it is 0.19 LU.)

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
    starts again from the new gain; the history is kept, since the input is
    metered before the gain. Real-time safe: no allocation, plain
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

    static constexpr double binLu = 0.5;
    /** A bin's own ratio counts as this many hops' worth against the window's overall
        ratio: ratio = (n * own + priorHops * overall) / (n + priorHops). */
    static constexpr double priorHops = 8.0;
    static constexpr int bins = 160; // -70 to +10 LUFS of input momentary loudness

private:
    void startWindow() noexcept;
    double predictLift() const noexcept; // dB; NaN until both histories hold audible hops

    double target = -14.0, lowest = 0.0, highest = 24.0;
    double requested = 0.0;
    bool started = false;

    int hopsToSkip = 0, hopsCounted = 0, windowLength = windowHops;
    bool everSettled = false;
    std::array<double, bins> historyHops {}, historyPower {}; // since reset
    std::array<double, bins> windowIn {}, windowOut {}, windowCount {}; // this window, at the current gain

    bool havePrevious = false;
    double previousGain = 0.0, previousLift = 0.0;

    double lastError = 0.0;
    bool settled = false, atLimit = false, measured = false;
};

} // namespace keel
