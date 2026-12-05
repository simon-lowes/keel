#pragma once

#include <vector>

namespace keel
{

/** Removes DC offset before the limiter (off by default).

    A second-order Butterworth high-pass at cornerHz, made with the bilinear
    transform (corner pre-warped, so it sits at cornerHz at every sample rate)
    and run in double precision. Its numerator is (1 - z^-1)^2, so DC is a
    double zero: a constant offset goes to exactly zero once the filter
    settles, and a slow drift is removed too. At 20 Hz it is 0.017 dB down and
    turns the phase by about 20 degrees; by 40 Hz it is 0.001 dB down. It adds
    no latency.

    Why it matters to a limiter: an offset lifts one polarity towards the
    ceiling, so that side limits harder and the other never reaches it.
    Removing it first gives the limiter symmetrical peaks to work with.

    Switching it on starts from silence: the first output sample equals the
    input, and the offset then fades out as the filter settles (to −60 dB in
    about 0.3 s), so there is no step. Switching it off would put the offset
    back in one sample, so the removed part fades back in over fadeSeconds
    first; after that the audio passes untouched again, bit for bit. Switching
    back on during that fade ramps the other way, from where it got to.

    Real-time safe: only prepare() allocates.
*/
class DcFilter
{
public:
    static constexpr double cornerHz = 5.0;
    static constexpr double fadeSeconds = 0.02;

    void prepare (double sampleRate, int numChannels);
    void reset() noexcept;

    void setEnabled (bool on) noexcept;
    bool isEnabled() const noexcept { return enabled; }

    /** True while the filter still changes the audio (on, or fading out). */
    bool isActive() const noexcept { return mix > 0.0; }

    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    /** The design's own response at a frequency (for tests and the report). */
    double magnitudeAt (double hz) const noexcept;
    double phaseDegreesAt (double hz) const noexcept;

    /** Coefficients, normalised so a0 = 1. */
    struct Coefficients
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };
    static Coefficients design (double sampleRate, double corner) noexcept;

private:
    struct State
    {
        double s1 = 0.0, s2 = 0.0;
    };

    double rate = 44100.0;
    Coefficients c;
    std::vector<State> state;
    bool enabled = false;
    double mix = 0.0, mixStep = 1.0;
};

} // namespace keel
