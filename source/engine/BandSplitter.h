#pragma once

namespace keel
{

/** Splits a detector signal into low, mid and high regions, for weighting (sidechain only).

    A 4th-order Linkwitz-Riley tree (each LR4 filter two cascaded 2nd-order
    Butterworth sections): low is the low-pass at the lower crossover; the
    high-pass there is split again at the upper crossover into mid and high. The
    three regions add up to an all-pass version of the input.

    For weighting, each region keeps a short amplitude envelope, and weightFactor()
    returns the envelope-weighted average of the three weights. A detector level
    multiplied by it follows the weights smoothly, and with every weight 1 the
    factor is exactly 1, so the level is exactly what it was.

    It never touches the audio; the limiter's gain stays wideband, so weighting
    detection can't colour the sound the way a split-band limiter's crossovers do.

    Real-time safe: no allocation at all.
*/
class BandSplitter
{
public:
    static constexpr double lowCrossoverHz = 150.0;
    static constexpr double highCrossoverHz = 5000.0;
    static constexpr double envelopeSeconds = 0.01;

    struct Bands
    {
        double low = 0.0, mid = 0.0, high = 0.0;
    };

    void prepare (double sampleRate) noexcept;
    void reset() noexcept;

    Bands process (double x) noexcept;

    /** Feeds x through the split and returns sum(w * envelope) / sum(envelope)
        (1 for silence). Exactly 1 when every weight is 1. */
    double weightFactor (double x, double lowWeight, double midWeight, double highWeight) noexcept;

private:
    /** 2nd-order state-variable filter (topology-preserving transform, Zavalishin). */
    struct Svf
    {
        double g = 0.0, k = 1.4142135623730951, s1 = 0.0, s2 = 0.0;
        void setCutoff (double hz, double rate) noexcept;
        void reset() noexcept { s1 = s2 = 0.0; }
        /** Returns the low-pass output; high-pass is written to `high`. */
        double process (double x, double& high) noexcept;
    };

    Svf lowA, lowLp, lowHp, highA, highLp, highHp;
    double envelopeCoefficient = 0.0;
    double lowPower = 0.0, midPower = 0.0, highPower = 0.0;
};

} // namespace keel
