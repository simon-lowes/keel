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

    void prepare (double sampleRate, int numChannels, int maxBlockSize, int detectFactor, double maxHoldSeconds = 0.0);
    void reset() noexcept;

    void setCeiling (double linearCeiling) noexcept;

    /** Low-end hold for this stage's own limiter (0..1, see PeakLimiter), so
        whatever little it catches on bass it doesn't catch cycle by cycle. */
    void setLowEndHold (double amount) noexcept;

    int getDetectFactor() const noexcept { return factor; }
    int getLatencySamples() const noexcept;

    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    std::uint64_t getSafetyCatches() const noexcept { return limiter.getSafetyCatches(); }
    float getCurrentGain() const noexcept { return limiter.getCurrentGain(); }

private:
    int factor = 1, channelCount = 1, maxBlock = 1;
    int detectorDelay = 0, spread = 0, delayLength = 0, delayWrite = 0;
    double margin = 1.0, ceiling = 1.0, lowEndHold = 0.0;

    void applyLimiterSettings() noexcept;

    TruePeakInterpolator detector;
    SlidingMinimum spreadMinimum;
    PeakLimiter limiter;
    std::vector<std::vector<float>> delay; // per channel, detector delay + spread
    std::vector<float> gainLimit;          // per sample of a block
};

} // namespace keel
