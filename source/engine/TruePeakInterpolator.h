#pragma once

#include <cstddef>
#include <vector>

namespace keel
{

/** Reconstructs the signal between samples and reports its peak.

    The reconstruction is r(t) = sum of x[k] f(t - k), with f a Kaiser-windowed
    sinc spanning tapsPerPhase samples. It's evaluated on a grid of `factor` points
    per sample (polyphase, so only the taps that matter are computed). Because the
    kernel is one continuous function, a coarse grid lands exactly on points of a
    finer one: an 8x detector and a 32x reference built with the same tapsPerPhase
    see the same r(t).

    push() takes one sample per channel and returns the largest |r(t)| over the
    sample interval [m - D, m - D + 1), where D = getLatencySamples(). The grid
    point at the start of that interval is the sample x[m - D] itself.

    Real-time safe: prepare() allocates; push() doesn't.
*/
class TruePeakInterpolator
{
public:
    void prepare (int numChannels, int factor, int tapsPerPhase, double attenuationDb);
    void reset() noexcept;

    int getFactor() const noexcept { return factor; }
    int getLatencySamples() const noexcept { return taps / 2; }

    /** Peak of |r(t)| over the interval that starts getLatencySamples() back. */
    float push (int channel, float sample) noexcept;

    /** The grid values of that interval (factor of them), as well as the peak. */
    float push (int channel, float sample, float* gridOut) noexcept;

    /** As push(), with the grid values in double precision. */
    float push (int channel, float sample, double* gridOut) noexcept;

    /** The sample that ends the interval the last push() reported (x[m - D + 1]),
        which is the next interval's first grid point. */
    double nextGridStart (int channel) const noexcept;

private:
    template <typename Grid>
    float pushImpl (int channel, float sample, Grid* gridOut) noexcept;

    // Every phase's sum at once, one lane per phase: each lane still adds its terms
    // in window order, exactly as a phase-by-phase dot product would, so the result
    // is bit for bit the same; the lanes only run side by side (and vectorise).
    template <int Lanes, typename Grid>
    float pushLanes (const double* x, double atSample, Grid* gridOut) noexcept;

    int factor = 1, taps = 2;
    std::size_t windowLength = 3;           // taps + 1
    std::vector<double> coefficients;       // [phase][windowLength], oldest sample first
    std::vector<double> byTap;              // the same, [windowLength][phase]
    std::vector<std::vector<double>> history; // per channel, doubled ring
    std::vector<std::size_t> position;
};

} // namespace keel
