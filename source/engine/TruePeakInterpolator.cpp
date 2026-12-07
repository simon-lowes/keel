#include "TruePeakInterpolator.h"

#include "FirDesign.h"

#include <algorithm>
#include <cmath>

namespace keel
{

void TruePeakInterpolator::prepare (int numChannels, int newFactor, int tapsPerPhase, double attenuationDb)
{
    factor = std::max (newFactor, 1);
    taps = std::max (2, tapsPerPhase + (tapsPerPhase & 1)); // even, so the centre is a sample
    windowLength = static_cast<std::size_t> (taps) + 1;

    const double halfWidth = 0.5 * taps;
    const double beta = fir::kaiserBeta (attenuationDb);

    // Window index i holds x[m - taps + i]; the point evaluated is t = m - D + p / factor,
    // so the tap for index i sits at t - k = (taps - i) - D + p / factor.
    coefficients.assign (static_cast<std::size_t> (factor) * windowLength, 0.0);
    for (int p = 0; p < factor; ++p)
        for (std::size_t i = 0; i < windowLength; ++i)
        {
            const double t = static_cast<double> (taps - static_cast<int> (i)) - halfWidth + static_cast<double> (p) / factor;
            coefficients[static_cast<std::size_t> (p) * windowLength + i] = fir::sinc (t) * fir::kaiserAt (t, halfWidth, beta);
        }

    byTap.assign (coefficients.size(), 0.0);
    for (std::size_t p = 0; p < static_cast<std::size_t> (factor); ++p)
        for (std::size_t i = 0; i < windowLength; ++i)
            byTap[i * static_cast<std::size_t> (factor) + p] = coefficients[p * windowLength + i];

    const auto channels = static_cast<std::size_t> (std::max (numChannels, 1));
    history.assign (channels, std::vector<double> (2 * windowLength, 0.0));
    position.assign (channels, 0);
}

void TruePeakInterpolator::reset() noexcept
{
    for (auto& h : history)
        std::fill (h.begin(), h.end(), 0.0);
    std::fill (position.begin(), position.end(), 0);
}

float TruePeakInterpolator::push (int channel, float sample) noexcept
{
    return pushImpl<float> (channel, sample, nullptr);
}

float TruePeakInterpolator::push (int channel, float sample, float* gridOut) noexcept
{
    return pushImpl (channel, sample, gridOut);
}

float TruePeakInterpolator::push (int channel, float sample, double* gridOut) noexcept
{
    return pushImpl (channel, sample, gridOut);
}

double TruePeakInterpolator::nextGridStart (int channel) const noexcept
{
    const auto c = static_cast<std::size_t> (channel);
    return history[c][position[c] + static_cast<std::size_t> (taps / 2) + 1];
}

template <typename Grid>
float TruePeakInterpolator::pushImpl (int channel, float sample, Grid* gridOut) noexcept
{
    const auto c = static_cast<std::size_t> (channel);
    auto& h = history[c];
    auto& pos = position[c];

    h[pos] = sample;
    h[pos + windowLength] = sample;
    pos = (pos + 1) % windowLength;
    const double* x = h.data() + pos;

    // Phase 0 is the sample itself (the sinc is zero at the other integers).
    const double atSample = x[static_cast<std::size_t> (taps / 2)];

    switch (factor)
    {
        case 4:  return pushLanes<4> (x, atSample, gridOut);
        case 8:  return pushLanes<8> (x, atSample, gridOut);
        case 16: return pushLanes<16> (x, atSample, gridOut);
        case 32: return pushLanes<32> (x, atSample, gridOut);
        default: break;
    }

    double peak = std::abs (atSample);
    if (gridOut != nullptr)
        gridOut[0] = static_cast<Grid> (atSample);

    for (int p = 1; p < factor; ++p)
    {
        const double* k = coefficients.data() + static_cast<std::size_t> (p) * windowLength;
        double sum = 0.0;
        for (std::size_t i = 0; i < windowLength; ++i)
            sum += k[i] * x[i];
        peak = std::max (peak, std::abs (sum));
        if (gridOut != nullptr)
            gridOut[p] = static_cast<Grid> (sum);
    }

    return static_cast<float> (peak);
}

// GCC's loop vectoriser would interleave pairs of window steps and shuffle; the
// straight-line form (one broadcast, Lanes / 2 multiplies and adds a step) is faster.
#if defined(__GNUC__) && ! defined(__clang__)
 #define KEEL_STRAIGHT_LANES __attribute__ ((optimize ("no-tree-loop-vectorize")))
#else
 #define KEEL_STRAIGHT_LANES
#endif

template <int Lanes, typename Grid>
KEEL_STRAIGHT_LANES float TruePeakInterpolator::pushLanes (const double* x, double atSample, Grid* gridOut) noexcept
{
    // Lane 0 is computed with the rest but not used: phase 0 is the sample itself.
    double sums[Lanes] = {};
    const double* k = byTap.data();
    for (std::size_t i = 0; i < windowLength; ++i, k += Lanes)
    {
        const double xi = x[i];
        for (int p = 0; p < Lanes; ++p)
            sums[p] += k[p] * xi;
    }

    double peak = std::abs (atSample);
    if (gridOut != nullptr)
        gridOut[0] = static_cast<Grid> (atSample);
    for (int p = 1; p < Lanes; ++p)
    {
        peak = std::max (peak, std::abs (sums[p]));
        if (gridOut != nullptr)
            gridOut[p] = static_cast<Grid> (sums[p]);
    }
    return static_cast<float> (peak);
}

} // namespace keel
