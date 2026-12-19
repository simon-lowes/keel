#pragma once

#include "Realtime.h"

#include <array>

namespace keel
{

/** Aim: finds the Input gain at which the master's integrated loudness reaches
    a target (off by default; meter-driven, it only ever moves the Input control).

    It keeps two histograms of 100 ms hops, both of BS.1770 momentary loudness
    (so the K-weighting and the integrated meter's arithmetic agree), in
    0.5 dB bins, from the start (or the last reset()):

    - the input's, before the Input gain: what the song does, whatever the
      gain. Every hop above -70 LUFS counts.
    - the limiter's loudness change per bin of *drive* (input momentary plus
      the Input gain in effect, the level the chain is pushed at): per bin,

          change = 10 log10 (sum of master power / sum of driven input power).

      Only hops at a settled gain count (settleHops after a move skipped), and,
      as before, only hops within 20 LU of the input's integrated loudness.

    The drive bins hold what the chain does at each level it has been pushed
    to, whichever part of the song pushed it there, so a quiet verse heard at a
    high gain tells Aim what a chorus would do at a lower one. To predict the
    master at any gain g, each input bin's loudness L becomes L + g + change
    (L + g), with the change read between the measured drives (linear in drive;
    below the lowest drive heard, the lowest's change; above the highest, the
    master grows along the slope the top 6 dB of drives show, held within
    [0, 1], or 1 if they span under 1.5 dB). The prediction is then gated and
    averaged as BS.1770 integrated loudness is (absolute gate -70 LUFS,
    relative gate 10 LU), and Aim solves for the gain at which it reaches the
    target, by bisection over the Input range.

    Because the model assumes no more limiting above the drives it has heard
    than they show, it predicts loud and the gain it picks is never above the
    ideal while it is still learning: Aim climbs, hears the new drives, and
    solves again. The answer covers the whole history at every step, so a
    section changing doesn't make it chase: a new section only moves the
    answer by its share of the song.

    Aim solves every window of windowHops counted hops (2 s), and moves Input by
    at most maxStepDb, only when the predicted error at the current gain is over
    deadbandLu. If the gain is changed from outside (the user moved Input), it
    skips settleHops and carries on: what it knows is indexed by drive, so it
    stays true at any gain. Real-time safe: fixed arrays, no allocation; a
    solve (once per window) takes about 0.1 ms, a hop between solves next to
    nothing.
*/
class LoudnessAim
{
public:
    static constexpr double hopSeconds = 0.1;
    static constexpr int settleHops = 5;     // 0.5 s: the 0.4 s momentary window plus latency
    static constexpr int windowHops = 20;    // 2 s of counted hops between solves
    static constexpr double maxStepDb = 6.0;
    static constexpr double settledLu = 0.25; // reported as settled within this
    static constexpr double deadbandLu = 0.1; // no step for an error this small

    static constexpr double binLu = 0.5;
    static constexpr double lowestLufs = -70.0;
    static constexpr int inputBins = 160;  // -70 to +10 LUFS
    static constexpr int driveBins = 210;  // -70 to +35 LUFS (input plus up to 24 dB of gain and more)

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
    double hop (double inputMomentary, double outputMomentary, double inputIntegrated, double appliedGainDb) noexcept KEEL_NONBLOCKING;

    /** The gain asked for (dB); appliedGainDb until the first step. */
    double getGainDb() const noexcept { return requested; }

    /** target - predicted master at the gain in effect, at the last solve (LU; positive: still too quiet). */
    double getErrorLu() const noexcept { return lastError; }

    /** True once a solve has found the gain in effect within settledLu of the target. */
    bool isSettled() const noexcept { return settled; }

    /** True when the target needs more (or less) gain than the range allows. */
    bool isAtLimit() const noexcept { return atLimit; }

    /** True once a window has been measured. */
    bool hasMeasured() const noexcept { return measured; }

    /** The master's integrated loudness the model predicts at `gainDb` (LUFS), from
        everything heard so far; -inf before anything was. */
    double predict (double gainDb) const noexcept;

private:
    struct Bin
    {
        double hops = 0.0, power = 0.0, outputPower = 0.0;
    };

    void startWindow() noexcept;
    void buildCurve() noexcept;
    double changeAt (double drive) const noexcept;

    double target = -14.0, lowest = 0.0, highest = 24.0;
    double requested = 0.0;
    bool started = false;

    int hopsToSkip = 0, hopsCounted = 0;

    std::array<Bin, inputBins> input {};
    std::array<Bin, driveBins> drive {};

    // The drive curve, rebuilt at each solve: measured drives (mean, dB) and their change (dB).
    std::array<double, driveBins> curveDrive {}, curveChange {};
    int curvePoints = 0;
    double topSlope = 1.0;

    double lastError = 0.0;
    bool settled = false, atLimit = false, measured = false;
};

} // namespace keel
