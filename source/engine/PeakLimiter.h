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

    Stereo link: at link 1 every channel gets the same gain, from the loudest
    channel (the classic linked limiter). Below 1 each channel runs its own
    minimum, release and boxes, fed a blend of what it needs itself (g_c) and the
    linked need (g, the smallest g_c), in the log domain: g_c^(1-link) * g^link.
    Since g <= g_c, the blend is never above g_c, so each channel's chain gets
    inputs it can't overshoot with and the argument above holds per channel, for
    any link, even one that changes every sample. Low-band link weighting raises
    the link towards 1 as bass takes over the signal (the same 180 Hz band the
    low-end hold uses), so the low end stays centred while the highs limit per
    channel.

    Steady link (0 by default, which is how Keel played before): below link 1,
    the link above shares a peak's gain between channels as it happens, so
    lowering it lets a peak in one channel leave the other alone; but then a
    channel that stays louder for a while also stays turned down on its own,
    and the image leans away from it. Steady link shares that slow part only.
    Each channel keeps a slow average of its log gain (s_c, a one-pole with
    steadySeconds' time constant, so a short dip barely moves it) and its gain
    is lowered by steadyLink * (min_k s_k - s_c), i.e. multiplied by
    (S / s_c)^steadyLink with S the smallest average. S <= s_c, so the factor
    is never above 1 and the gain never above what the channel's chain gave:
    the ceiling argument above is untouched, for any steady link.

    At link 1 only the first chain runs and the rest are copied from it when the
    link drops (its state suits every channel then). Coming back to 1, all the
    chains keep running until their windows and boxes hold nothing from before,
    and only then does the first one take over again: until then its state may
    not suit the other channels.

    Fine peaks (off by default): a sampled peak reads low by however far the
    waveform's crest falls from the nearest sample, which depends on where the
    samples happen to land. On steady high-frequency content that changes slowly
    as the crest drifts against the sample grid, and the gain follows it: a slow
    wobble that puts sidebands around the tone. With fine peaks on, at every
    local maximum of |x| the detector fits A cos(w (t - t0)) through the three
    samples around it (exact for a sinusoid, whatever the sample phase) and asks
    for the gain the crest A needs, at the sample after the maximum (it's only
    known then). The estimate is capped at what a signal band-limited to
    maxStepRadians could reach. This only ever adds lower needs to the minimum,
    so the ceiling argument above is untouched; at oversampled rates the gain
    then barely depends on the sample phase.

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
        double stereoLink = 1.0;       // 0..1: 1 one gain for all channels, 0 each its own
        double lowBandLink = 1.0;      // 0..1: how far bass pushes the link towards 1
        bool finePeaks = false;        // also catch the peak between samples (see the class comment)
        double steadyLink = 0.0;       // 0..1: how far the channels' slow gain is shared (see the class comment)
    };

    /** Time constant of the slow gain average steady link shares. */
    static constexpr double steadySeconds = 0.25;

    /** The peak of a local maximum of |x| at b (neighbours a and c), read off
        the sinusoid through the three samples; parabolic when the curve is nearly
        flat. Never below |b| nor above |b| / cosHalfMaxStep (the most a signal
        band-limited to that step can rise between samples). Exposed for tests. */
    static float finePeak (float a, float b, float c, double cosHalfMaxStep) noexcept;

    /** lookaheadSeconds sets the latency, fixed until the next prepare().
        maxStepRadians bounds the signal's highest frequency per sample (for fine
        peaks; pi at the base rate, pi / factor when oversampled by factor). */
    void prepare (double sampleRate, int numChannels, double lookaheadSeconds, double maxHoldSeconds, double maxStepRadians = 3.141592653589793);
    void reset() noexcept;

    /** Shortens the look-ahead, and so the latency, to lookaheadSeconds (at least one
        sample, at most what prepare() was given; prepare() leaves it at the most).
        A shorter look-ahead also caps the attack, as above. Resets, so call it only
        when the latency is allowed to change. Allocates nothing. */
    void setLookahead (double lookaheadSeconds) noexcept;

    void setSettings (const Settings& newSettings) noexcept;

    /** Processes in place. Channel count must match prepare(). */
    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    /** As process(), but each sample's gain is also held at or below gainLimit[i]
        (one value per sample, linked across channels). A detector that sees more
        than the samples, such as a true-peak estimate, feeds this. */
    void process (float* const* channels, int numChannels, int numSamples, const float* gainLimit) noexcept;

    /** As above, but the low-end hold and low-band link measure their bass in
        another signal: bassLevel[i] (its peak, linked across channels) and
        bassMono[i] (its mono sum), one value each per sample, instead of the
        audio. nullptr: the audio, exactly as above. The hold only widens the
        minimum window, so the ceiling argument is untouched whatever this reads. */
    void process (float* const* channels, int numChannels, int numSamples, const float* gainLimit,
                  const float* bassLevel, const double* bassMono) noexcept;

    int getLatencySamples() const noexcept { return delaySamples; }

    /** The ceiling in force (linear, as the gain computer uses it). */
    float getCeiling() const noexcept { return ceiling; }

    /** Gain applied to the most recent sample (linear; the lowest across channels). */
    float getCurrentGain() const noexcept { return lastGain; }

    /** Gain applied to one channel's most recent sample (linear). */
    float getChannelGain (int channel) const noexcept;

    /** Link in force for the most recent sample (stereo link raised by bass). */
    double getCurrentLink() const noexcept { return currentLink; }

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

    /** Everything that turns a channel's needed gain into its smoothed gain. */
    struct Chain
    {
        SlidingMinimum minimum;
        Box box1, box2;
        double logReleased = 0.0, depthAverage = 0.0;
        double logSteady = 0.0; // slow average of log gain, for steady link
        float gain = 1.0f;

        void prepare (std::size_t maxWindow, std::size_t maxBoxLength);
        void reset() noexcept;
        void setBoxLength (std::size_t length) noexcept;
    };

    void applySettings() noexcept;
    void sizeForDelay() noexcept;
    void analyseBass (float linkedPeak, double mono) noexcept;
    std::size_t lowEndHold() const noexcept;
    double bassShare() const noexcept;
    void updateSteady (Chain& chain, float gain) noexcept;
    float smooth (Chain& chain, float needed, std::size_t window, double releaseCoefficient, double adaptivity) noexcept;

    double sampleRate = 44100.0;
    int channelCount = 0;
    int delaySamples = 1, maxDelaySamples = 1;
    std::size_t maxHoldSamples = 0, maxBoxLength = 1;

    Settings settings;
    float ceiling = 1.0f;
    std::size_t holdSamples = 0, boxLength = 1;
    double releaseSamples = 1.0;

    // Low-end hold.
    LowPass bassFilter1, bassFilter2;
    double bassEnvelope = 0.0, fullEnvelope = 0.0, monoEnvelope = 0.0, envelopeDecay = 0.0;
    bool bassPositive = false;
    std::size_t sampleCounter = 0, lastUpCrossing = 0, bassPeriod = 0, maxBassPeriod = 0, currentHold = 0;
    bool haveUpCrossing = false;

    // Adaptive release, in the log domain (nepers).
    double depthCoefficient = 0.0;

    // Steady link: one-pole coefficient of the slow log-gain average.
    double steadyCoefficient = 0.0;
    bool steadyRunning = false;

    // One chain per channel; only the first while fully linked.
    std::vector<Chain> chains;
    bool allChains = false;
    std::size_t linkedRun = 0, resyncSamples = 0;
    double currentLink = 1.0;
    float lastGain = 1.0f;
    std::uint64_t safetyCatches = 0;

    std::vector<std::vector<float>> delay;
    int delayWrite = 0;

    // Fine peaks: the two previous input samples per channel.
    std::vector<float> previous1, previous2;
    double cosHalfMaxStep = 0.0;
};

} // namespace keel
