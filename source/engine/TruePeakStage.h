#pragma once

#include "PeakLimiter.h"
#include "SlidingMinimum.h"
#include "TruePeakInterpolator.h"

#include <cstdint>
#include <vector>

namespace keel
{

/** The last stage before the output: guarantees the ceiling between samples too.

    A detector reconstructs the signal at `detectFactor` points per sample (see
    TruePeakInterpolator) and takes the peak of each sample interval. The true
    peak can sit between grid points, but not by much: the reconstruction is
    band-limited to sigma (radians per sample), and a band-limited signal falls
    no faster than M cos(sigma s) from a peak M (Boas; Duffin and Schaeffer), so
    the grid is never more than a factor cos(sigma / (2 detectFactor)) under.
    The stage aims at the ceiling times that factor, which is the "margin": about
    0.87 dB at 4x, 0.21 dB at 8x and 0.05 dB at 16x.

    Each interval's peak becomes a gain limit, spread over a few samples either
    side (the reconstruction around a peak leans on its neighbours), and drives a
    short look-ahead PeakLimiter. With detectFactor 1 it's a plain sample-peak
    safety stage (after the downsampler, which can overshoot).

    Tight mode (off by default; how Keel played before): instead of aiming the
    whole margin low, the stage bounds each grid interval's true peak. Through
    four neighbouring grid points it fits a cubic p; between grid points the
    reconstruction r differs from p by at most |r''''| / 24 times the node
    polynomial, and Bernstein's inequality bounds |r''''| by sigma^4 M for a
    signal band-limited to sigma with peak M. With grid step h the error is at
    most (9/16) (sigma h)^4 M / 24 on a middle interval and (sigma h)^4 M / 24
    on an end one: the first and last of a sample's intervals take all four
    nodes from this sample's grid and the next sample, so no state carries over. So
    the interval's |r| is at most max|p| + k M, and holding every max|p| to
    (1 - k) times the ceiling holds M to the ceiling (at M itself, M <= (1 - k)
    ceiling + k M). Margins that leaves: about 0.22 dB at 4x, 0.015 dB at 8x
    and 0.002 dB at 16x, against 0.87, 0.21 and 0.05 dB. Same latency.

    Real-time safe: prepare() allocates; nothing else does.
*/
class TruePeakStage
{
public:
    static constexpr int tapsPerPhase = 64;
    static constexpr double attenuationDb = 100.0;
    static constexpr int spreadSamples = tapsPerPhase / 2;
    static constexpr double lookaheadSeconds = 0.001;
    static constexpr double releaseSeconds = 0.02;

    /** Highest frequency in the reconstruction, as a fraction of the sample rate:
        the kernel's transition band ends about here. */
    static constexpr double bandwidth = 0.56;

    /** Gain the stage aims below the ceiling for a detector factor (1 for 1x). */
    static double marginFor (int detectFactor) noexcept;

    /** Tight mode: the cubic bound's error, as a fraction of the peak, for a
        middle interval (endInterval false) or a sample's first or last interval. */
    static double tightErrorFor (int detectFactor, bool endInterval) noexcept;

    /** Tight mode's worst-case margin (the last interval's), 1 for 1x. */
    static double tightMarginFor (int detectFactor) noexcept;

    /** Largest |p(u)| over [u0, u1] for the cubic through (-1, a), (0, b), (1, c),
        (2, d). Public for testing. */
    static double cubicPeak (double a, double b, double c, double d, double u0, double u1) noexcept;

    void prepare (double sampleRate, int numChannels, int maxBlockSize, int detectFactor, double maxHoldSeconds = 0.0);
    void reset() noexcept;

    void setCeiling (double linearCeiling) noexcept;

    /** Low-end hold for this stage's own limiter (0..1, see PeakLimiter), so
        whatever little it catches on bass it doesn't catch cycle by cycle. */
    void setLowEndHold (double amount) noexcept;

    /** Tight mode (see the class comment); takes effect at once. */
    void setTight (bool shouldBeTight) noexcept;
    bool isTight() const noexcept { return tight; }

    int getDetectFactor() const noexcept { return factor; }
    int getLatencySamples() const noexcept;

    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    std::uint64_t getSafetyCatches() const noexcept { return limiter.getSafetyCatches(); }
    float getCurrentGain() const noexcept { return limiter.getCurrentGain(); }

private:
    int factor = 1, channelCount = 1, maxBlock = 1;
    int detectorDelay = 0, spread = 0, delayLength = 0, delayWrite = 0;
    double margin = 1.0, ceiling = 1.0, lowEndHold = 0.0;
    bool tight = false;
    double middleScale = 1.0, endScale = 1.0; // tight mode: 1 / (1 - k)

    void applyLimiterSettings() noexcept;
    // Tight mode: this sample interval's bound, or `floor` if the bound is lower.
    float tightPeak (int channel, float x, double floor) noexcept;

    TruePeakInterpolator detector;
    SlidingMinimum spreadMinimum;
    PeakLimiter limiter;
    std::vector<std::vector<float>> delay; // per channel, detector delay + spread
    std::vector<float> gainLimit;          // per sample of a block
    std::vector<double> grid;              // tight mode: grid values 0 .. factor
};

} // namespace keel
