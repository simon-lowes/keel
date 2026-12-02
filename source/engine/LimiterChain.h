#pragma once

#include "Oversampler.h"
#include "PeakLimiter.h"
#include "TruePeakStage.h"

#include <array>
#include <cstdint>

namespace keel
{

/** The whole limiter: oversample, fast peak stage, downsample, safety stage.

    The peak stage runs at the oversampled rate, so it already catches most of
    what lies between base-rate samples. Downsampling can still overshoot a little,
    so a safety stage follows whenever there's something to catch: a true-peak
    stage in true-peak mode, or a sample-peak one when oversampling is on.

    Everything for every oversampling factor and detector is built in prepare(),
    so switching between them later allocates nothing. Latency is exact and
    changes with the factor and the true-peak setting.
*/
class LimiterChain
{
public:
    struct Settings
    {
        double ceiling = 1.0;         // linear
        double attackSeconds = 0.0015;
        double holdSeconds = 0.0;
        double releaseSeconds = 0.05;
        int oversampling = 1;         // 1, 2, 4, 8 or 16
        bool truePeak = false;
        int truePeakFactor = 8;       // detector grid: 4, 8 or 16
    };

    static constexpr int maxOversampling = 16;

    void prepare (double sampleRate, int numChannels, int maxBlockSize, double lookaheadSeconds, double maxHoldSeconds);
    void reset() noexcept;

    /** Takes effect at once; changing oversampling or true peak resets the filters. */
    void setSettings (const Settings& newSettings) noexcept;
    const Settings& getSettings() const noexcept { return settings; }

    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    int getLatencySamples() const noexcept;

    /** Latency the given settings would have (for reporting before switching). */
    int latencyFor (const Settings& candidate) const noexcept;

    /** Main-stage gain applied most recently (linear). */
    float getCurrentGain() const noexcept;

    std::uint64_t getSafetyCatches() const noexcept;

private:
    static int factorIndex (int factor) noexcept;   // 1, 2, 4, 8, 16 -> 0..4
    static int detectorIndex (int factor) noexcept; // 1, 4, 8, 16 -> 0..3
    bool safetyActive (const Settings& s) const noexcept { return s.truePeak || s.oversampling > 1; }
    int safetyFactor (const Settings& s) const noexcept { return s.truePeak ? s.truePeakFactor : 1; }
    void applySettings (bool structural) noexcept;

    double sampleRate = 44100.0;
    int channelCount = 1, maxBlock = 512, lookaheadBase = 1;

    Settings settings;
    Oversampler oversampler;
    std::array<PeakLimiter, 5> peakStages;     // one per oversampling factor
    std::array<TruePeakStage, 4> safetyStages; // one per detector factor
    PeakLimiter* peak = nullptr;
    TruePeakStage* safety = nullptr;
};

} // namespace keel
