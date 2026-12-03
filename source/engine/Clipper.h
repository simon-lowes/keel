#pragma once

#include <array>
#include <vector>

namespace keel
{

/** A soft-knee clipper with antiderivative anti-aliasing (ADAA).

    The curve, in units of the threshold T (u = x / T): straight up to 1 - k,
    a quadratic knee from 1 - k to 1 + k that meets 1 with zero slope, then flat
    at 1. k = knee / 2, so knee 0 is a hard clip and knee 1 bends from T / 2 to
    3T / 2. The output never exceeds T.

    ADAA (Parker, Zavalishin and Le Bivic, DAFx 2016) replaces f(x[n]) with the
    mean of f over the straight line from x[n-1] to x[n], computed exactly from
    the antiderivative; order 2 averages again with the second antiderivative.
    Both act as gentle low-pass filters on the nonlinearity, which is where
    aliasing comes from.

    Only the residual r(u) = f(u) - u goes through ADAA; the dry signal passes
    straight through. ADAA is linear in the curve, so this aliases exactly as
    little as running the whole curve through it, but it never low-passes or
    delays the unclipped part: below the knee the output equals the input
    bit for bit, and the clipper adds no latency. The cost is that the residual
    lands half a sample (order 1) or one sample (order 2) late, so a peak can
    poke slightly above T; the limiter after the clipper catches that.

    The residual's antiderivatives are zero below the knee, so the sums carry
    no large terms that cancel. Real-time safe: only prepare() allocates.
*/
class Clipper
{
public:
    void prepare (int numChannels);
    void reset() noexcept;

    void setThreshold (double linear) noexcept;
    double getThreshold() const noexcept { return threshold; }

    /** 0 (hard) to 1 (widest knee). */
    void setKnee (double knee) noexcept;

    /** 0: plain clipping (for measurement), 1 or 2: ADAA order. */
    void setOrder (int order) noexcept;
    int getOrder() const noexcept { return adaaOrder; }

    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    /** The static curve, normalised (threshold 1), and its residual's antiderivatives. */
    static double curve (double u, double halfKnee) noexcept;
    static double residual (double u, double halfKnee) noexcept;
    static double residual1 (double u, double halfKnee) noexcept;
    static double residual2 (double u, double halfKnee) noexcept;

private:
    double processSample (int channel, double u) noexcept;

    struct State
    {
        double u1 = 0.0, u2 = 0.0; // previous two inputs, normalised
    };

    std::vector<State> state;
    double threshold = 1.0, inverseThreshold = 1.0, halfKnee = 0.0;
    int adaaOrder = 1;
};

} // namespace keel
