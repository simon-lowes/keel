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

} // namespace keel
