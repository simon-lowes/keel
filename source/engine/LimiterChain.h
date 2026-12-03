#pragma once

#include "Oversampler.h"
#include "PeakLimiter.h"
#include "SlowStage.h"
#include "TruePeakStage.h"

#include <array>
#include <cstdint>

namespace keel
{

/** The whole limiter: slow stage, oversample, fast peak stage, downsample,
    safety stage.

    The slow stage rides the level gently at the base rate (no latency), then the
    fast stage catches whatever peaks remain.

    The peak stage runs at the oversampled rate, so it already catches most of
    what lies between base-rate samples. Downsampling can still overshoot a little,
    so a safety stage follows whenever there's something to catch: a true-peak
    stage in true-peak mode, or a sample-peak one when oversampling is on.

    Detection weights and M/S link shape what the slow stage reacts to; the
    stereo link shapes how the fast stage shares gain between channels. None of
    them filters the audio, so at zero gain reduction the chain still nulls. The
    safety stage stays linked: it only catches the little that gets past.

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
        double lowEndHold = 0.0;        // 0..1, see PeakLimiter
        double releaseAdaptivity = 0.0; // 0..1, both stages
        double ride = 0.0;              // 0..1: slow stage amount
        double rideReleaseSeconds = 0.25;
        int oversampling = 1;         // 1, 2, 4, 8 or 16
        bool truePeak = false;
        int truePeakFactor = 8;       // detector grid: 4, 8 or 16

        // Fast stage: 1 one gain for all channels; below 1 each channel limits
        // more on its own, with bass pulling the link back up (lowBandLink).
        double stereoLink = 1.0;
        double lowBandLink = 1.0;

        // Slow stage detection: region weights (0..4, 1 neutral) and how much
        // the side signal counts (0..1). See SlowStage.
        double lowWeight = 1.0;
        double midWeight = 1.0;
        double highWeight = 1.0;
        double msLink = 1.0;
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

    /** Total gain (slow times fast stage) applied most recently (linear). */
    float getCurrentGain() const noexcept;

    /** The fast stage now in use (for its hold and bass-period readouts). */
    const PeakLimiter& getPeakStage() const noexcept { return *peak; }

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
    SlowStage slowStage;
    Oversampler oversampler;
    std::array<PeakLimiter, 5> peakStages;     // one per oversampling factor
    std::array<TruePeakStage, 4> safetyStages; // one per detector factor
    PeakLimiter* peak = nullptr;
    TruePeakStage* safety = nullptr;
};

} // namespace keel
