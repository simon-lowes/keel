#pragma once

#include "SlidingMinimum.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace keel
{

/** The fast, look-ahead peak stage: a sample-peak brickwall that never lets a
    sample past the ceiling.

    For every input sample it works out the gain that sample needs to sit at the
    ceiling, takes the exact minimum of that over a window at least as long as the
    look-ahead, lets the result recover with an exponential (log-domain) release,
    then smooths it with two equal box filters (a triangular, S-shaped attack).
    The gain is applied to the audio delayed by the look-ahead.

    Why it can't overshoot: the gain applied with the delayed sample x[n-D] is a
    weighted average (positive weights summing to one) of minimum-window outputs
    m[k], k in [n-Bt+1, n], where Bt = 2B-1 is the box stack's length. Each window
    [k-W+1, k] contains n-D as long as Bt <= D+1 and W >= D+1, so every m[k] is at
    most the gain x[n-D] needs, and so is their average. The release only ever
    lowers m, which keeps that true. Box lengths are each capped at (D+2)/2, so
    changing the attack mid-stream keeps the bound too. Tests check it.

    Low-end hold: a band below about 180 Hz is split off the linked detector
    signal (sidechain only), and the time between its upward zero crossings
    gives the bass period. While bass is a large part of the signal, the hold
    is stretched to a share of that period, so the gain stays flat across a bass
    cycle instead of following its waveform (which is what makes a limiter
    distort bass). A longer hold only widens the minimum window, so the
    ceiling argument above is untouched.

    Adaptive release: the recovery slows (up to 5x) the longer and deeper gain
    reduction has been, so a lone transient springs back quickly while sustained
    limiting doesn't pump. Release only ever lowers the gain less, never raises it
    past the minimum, so this can't affect the ceiling either.

    Real-time safe: prepare() allocates; nothing else does.
*/
class PeakLimiter
{
public:
    struct Settings
    {
        double ceiling = 1.0;          // linear, > 0
        double attackSeconds = 0.0015; // clamped to the look-ahead
        double holdSeconds = 0.0;      // extra time the gain stays down after a peak
        double releaseSeconds = 0.05;  // time constant of the recovery
        double lowEndHold = 0.0;       // 0..1: hold for this share of the bass period (0 off)
        double releaseAdaptivity = 0.0; // 0..1: how much sustained reduction slows the release
    };

    /** lookaheadSeconds sets the latency, fixed until the next prepare(). */
    void prepare (double sampleRate, int numChannels, double lookaheadSeconds, double maxHoldSeconds);
    void reset() noexcept;

    void setSettings (const Settings& newSettings) noexcept;

    /** Processes in place. Channel count must match prepare(). */
    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    /** As process(), but each sample's gain is also held at or below gainLimit[i]
        (one value per sample, linked across channels). A detector that sees more
        than the samples, such as a true-peak estimate, feeds this. */
    void process (float* const* channels, int numChannels, int numSamples, const float* gainLimit) noexcept;

    int getLatencySamples() const noexcept { return delaySamples; }

    /** Gain applied to the most recent sample (linear). */
    float getCurrentGain() const noexcept { return lastGain; }

    /** Hold in force for the most recent sample, in samples (user hold or low-end hold). */
    std::size_t getCurrentHoldSamples() const noexcept { return currentHold; }

    /** Bass period the low-end hold measured most recently, in samples (0: none found). */
    std::size_t getBassPeriodSamples() const noexcept { return bassPeriod; }

    /** Samples the last-resort clamp had to catch by more than float rounding (should stay 0). */
    std::uint64_t getSafetyCatches() const noexcept { return safetyCatches; }

private:
    struct Box
    {
        std::vector<double> history; // ring of the last `capacity` inputs
        std::size_t capacity = 1, write = 0, length = 1, sinceResync = 0;
        double sum = 0.0;

        void prepare (std::size_t maxLength);
        void reset (double value) noexcept;
        void setLength (std::size_t newLength) noexcept;
        double process (double value) noexcept;
        void resync() noexcept;
    };

    /** Second-order state-variable low-pass (topology-preserving transform), in double. */
    struct LowPass
    {
        double g = 0.0, k = 1.4142135623730951, s1 = 0.0, s2 = 0.0;
        void setCutoff (double hz, double rate) noexcept;
        void reset() noexcept { s1 = s2 = 0.0; }
        double process (double x) noexcept;
    };

    void applySettings() noexcept;
    std::size_t lowEndHoldFor (float linkedPeak, double mono) noexcept;

    double sampleRate = 44100.0;
    int channelCount = 0;
    int delaySamples = 1;
    std::size_t maxHoldSamples = 0, maxBoxLength = 1;

    Settings settings;
    float ceiling = 1.0f;
    std::size_t holdSamples = 0, boxLength = 1;
    double releaseSamples = 1.0;

    // Low-end hold.
    LowPass bassFilter1, bassFilter2;
    double bassEnvelope = 0.0, fullEnvelope = 0.0, envelopeDecay = 0.0;
    bool bassPositive = false;
    std::size_t sampleCounter = 0, lastUpCrossing = 0, bassPeriod = 0, maxBassPeriod = 0, currentHold = 0;
    bool haveUpCrossing = false;

    // Adaptive release, all in the log domain (nepers).
    double logReleased = 0.0, depthAverage = 0.0, depthCoefficient = 0.0;

    SlidingMinimum minimum;
    Box box1, box2;
    float lastGain = 1.0f;
    std::uint64_t safetyCatches = 0;

    std::vector<std::vector<float>> delay;
    int delayWrite = 0;
};

} // namespace keel
