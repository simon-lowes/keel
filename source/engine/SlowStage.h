#pragma once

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
    };

    void prepare (double sampleRate) noexcept;
    void reset() noexcept;
    void setSettings (const Settings& newSettings) noexcept;

    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    /** Gain applied to the most recent sample (linear). */
    float getCurrentGain() const noexcept { return lastGain; }

private:
    void applySettings() noexcept;

    double sampleRate = 44100.0;
    Settings settings;
    double logCeiling = 0.0, attackCoefficient = 0.0, releaseSamples = 1.0, depthCoefficient = 0.0;
    double envelope = 0.0, depthAverage = 0.0;
    float lastGain = 1.0f;
};

} // namespace keel
