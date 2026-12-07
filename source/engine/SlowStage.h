#pragma once

#include "BandSplitter.h"

#include <array>
#include <cstddef>

namespace keel
{

/** The slow stage: a gentle gain ride ahead of the fast peak stage, so the fast
    stage only has to catch what's left.

    It follows how far the linked peak level goes over the ceiling (in the log
    domain), with a smooth attack and a slow, program-dependent release: the
    longer and deeper it has been reducing, the slower it lets go. Its gain is
    exp(-amount * envelope), so at amount 0, or whenever nothing has gone over the
    ceiling, it's exactly 1 and the limiter still nulls.

    It has no look-ahead and adds no latency; it can lag a transient, which is
    fine because the fast stage after it guarantees the ceiling. It runs at the
    base rate, before oversampling: its gain changes far too slowly to need more.

    Frequency-aware detection: the detector can weight the low, mid and high
    regions (see BandSplitter) and count the side signal less than the mid. For
    stereo, max(|L|, |R|) is exactly |M| + |S| with M = (L + R) / 2 and
    S = (L - R) / 2, so the weighted detector is |M| f_M + msLink |S| f_S, where
    f is BandSplitter's weight factor for that signal (the envelope-weighted
    average of the region weights). With every weight 1 and msLink 1 that is the
    plain peak again, and the plain peak code runs. Turning the low weight down
    stops a kick or bass line from riding the whole mix; turning msLink down
    stops wide reverbs and stereo synths from doing it. Only detection changes:
    the gain is still one wideband gain on every channel, and the fast stage
    after this one still sees every sample as it is, so the ceiling is untouched.

    External key: process() can also take a key level per sample (already
    scaled by the key gain). The detector then reads the larger of the two, so
    the key can only add reduction; the fast stage still sees the audio as it
    is, so the ceiling is untouched.

    Real-time safe: no allocation at all.
*/
class SlowStage
{
public:
    struct Settings
    {
        double ceiling = 1.0;            // linear, > 0
        double amount = 0.0;             // 0..1: share of the overshoot it takes
        double attackSeconds = 0.01;
        double releaseSeconds = 0.25;
        double releaseAdaptivity = 0.0;  // 0..1, as in the fast stage
        double lowWeight = 1.0;          // detection weight per region, 0..4
        double midWeight = 1.0;
        double highWeight = 1.0;
        double msLink = 1.0;             // 0..1: how much the side signal counts (stereo)
    };

    void prepare (double sampleRate) noexcept;
    void reset() noexcept;
    void setSettings (const Settings& newSettings) noexcept;

    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    /** As process(), with the detector reading at least keyLevel[i] (linear, one
        value per sample; nullptr for none). If gains isn't nullptr, the gain
        applied to each sample is written there too. */
    void process (float* const* channels, int numChannels, int numSamples, const float* keyLevel, double* gains) noexcept;

    /** Gain applied to the most recent sample (linear). */
    float getCurrentGain() const noexcept { return lastGain; }

private:
    void applySettings() noexcept;
    double detectorLevel (float* const* channels, int numChannels, int i) noexcept;

    double sampleRate = 44100.0;
    Settings settings;
    double logCeiling = 0.0, attackCoefficient = 0.0, releaseSamples = 1.0, depthCoefficient = 0.0;
    double envelope = 0.0, depthAverage = 0.0;
    float lastGain = 1.0f;

    // Weighted detection (stereo uses mid and side, mono the one channel).
    bool weightedDetection = false, splittersFresh = false, splitBands = false;
    double lowWeight = 1.0, midWeight = 1.0, highWeight = 1.0, msLink = 1.0;
    std::array<BandSplitter, 2> splitters;
};

} // namespace keel
