#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <vector>

namespace keel::fir
{

/** Modified Bessel function of the first kind, order zero (power series). */
inline double besselI0 (double x) noexcept
{
    double sum = 1.0, term = 1.0;
    const double quarterSquare = 0.25 * x * x;
    for (int k = 1; k < 64; ++k)
    {
        term *= quarterSquare / (static_cast<double> (k) * static_cast<double> (k));
        sum += term;
        if (term < sum * 1.0e-17)
            break;
    }
    return sum;
}

/** Kaiser's beta for a stopband attenuation in dB (Kaiser, 1974). */
inline double kaiserBeta (double attenuationDb) noexcept
{
    if (attenuationDb > 50.0)
        return 0.1102 * (attenuationDb - 8.7);
    if (attenuationDb >= 21.0)
        return 0.5842 * std::pow (attenuationDb - 21.0, 0.4) + 0.07886 * (attenuationDb - 21.0);
    return 0.0;
}

/** Kaiser window value at tap n of a window `length` taps long. */
inline double kaiser (std::size_t n, std::size_t length, double beta) noexcept
{
    if (length < 2)
        return 1.0;
    const double r = 2.0 * static_cast<double> (n) / static_cast<double> (length - 1) - 1.0;
    return besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / besselI0 (beta);
}

/** Kaiser window as a function of time: t from -halfWidth to halfWidth. */
inline double kaiserAt (double t, double halfWidth, double beta) noexcept
{
    const double r = t / halfWidth;
    if (std::abs (r) > 1.0)
        return 0.0;
    return besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / besselI0 (beta);
}

inline double sinc (double x) noexcept
{
    if (std::abs (x) < 1.0e-12)
        return 1.0;
    const double px = std::numbers::pi * x;
    return std::sin (px) / px;
}

/** A Kaiser-windowed sinc low-pass, odd length, symmetric about its centre.
    cutoff is the -6 dB point as a fraction of the sample rate (0 to 0.5).
    The taps are scaled so they sum to `dcGain`. */
inline std::vector<double> windowedSincLowpass (std::size_t length, double cutoff, double attenuationDb, double dcGain)
{
    std::vector<double> taps (length);
    const double centre = 0.5 * static_cast<double> (length - 1);
    const double beta = kaiserBeta (attenuationDb);
    double sum = 0.0;

    for (std::size_t n = 0; n < length; ++n)
    {
        const double t = static_cast<double> (n) - centre;
        taps[n] = 2.0 * cutoff * sinc (2.0 * cutoff * t) * kaiser (n, length, beta);
        sum += taps[n];
    }

    for (auto& t : taps)
        t *= dcGain / sum;

    return taps;
}

} // namespace keel::fir
