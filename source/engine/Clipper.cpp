#include "Clipper.h"

#include <algorithm>
#include <cmath>

namespace keel
{

namespace
{
    // Below these input differences the divided differences lose precision, so
    // the limit forms take over. Order 2 divides twice, so it needs more room.
    constexpr double firstOrderEpsilon = 1.0e-6;
    constexpr double secondOrderEpsilon = 1.0e-3;
}

// For u >= 0 with a = 1 - k, b = 1 + k, d = u - b:
//   u <= a:      r = 0,               R1 = 0,                     R2 = 0
//   a < u <= b:  r = -(u-a)^2 / 4k,   R1 = -(u-a)^3 / 12k,        R2 = -(u-a)^4 / 48k
//   u > b:       r = 1 - u,           R1 = -2k^2/3 - k d - d^2/2,  R2 = -k^3/3 - 2k^2 d/3 - k d^2/2 - d^3/6
// r is odd, R1 even and R2 odd. With k = 0 the knee is empty and this is a hard clip.

double Clipper::residual (double u, double k) noexcept
{
    const double a = std::abs (u);
    double r = 0.0;
    if (a > 1.0 + k)
        r = 1.0 - a;
    else if (a > 1.0 - k)
        r = -(a - 1.0 + k) * (a - 1.0 + k) / (4.0 * k);
    return u < 0.0 ? -r : r;
}

double Clipper::residual1 (double u, double k) noexcept
{
    const double a = std::abs (u);
    if (a > 1.0 + k)
    {
        const double d = a - 1.0 - k;
        return -2.0 * k * k / 3.0 - k * d - 0.5 * d * d;
    }
    if (a > 1.0 - k)
    {
        const double e = a - 1.0 + k;
        return -e * e * e / (12.0 * k);
    }
    return 0.0;
}

double Clipper::residual2 (double u, double k) noexcept
{
    const double a = std::abs (u);
    double r = 0.0;
    if (a > 1.0 + k)
    {
        const double d = a - 1.0 - k;
        r = -k * k * k / 3.0 - 2.0 * k * k * d / 3.0 - 0.5 * k * d * d - d * d * d / 6.0;
    }
    else if (a > 1.0 - k)
    {
        const double e = a - 1.0 + k;
        r = -e * e * e * e / (48.0 * k);
    }
    return u < 0.0 ? -r : r;
}

// Order-2 ADAA is r = 2 R2[u0, u1, u2], twice the second divided difference of R2.
// On one piece R2 is a polynomial, and for a polynomial that divided difference
// has a closed form in the points themselves, with no cancellation:
//   cubic c3 x^3 + c2 x^2 + ...:  c2 + c3 (x0 + x1 + x2)
//   quartic c4 x^4:               c4 (x0^2 + x1^2 + x2^2 + x0 x1 + x0 x2 + x1 x2)
// So above the knee (R2 = -k^3/3 - 2k^2 d/3 - k d^2/2 - d^3/6), r = -k - (d0 + d1 + d2) / 3,
// and in the knee (R2 = -e^4 / 48k), r = -(sum of the six products) / 24k.
// Each reduces to r(u) when the three points coincide.
bool Clipper::samePieceSecondOrder (double u0, double u1, double u2, double k, double& r) noexcept
{
    auto piece = [k] (double u)
    {
        const double a = std::abs (u);
        if (a > 1.0 + k)
            return u < 0.0 ? -2 : 2;
        if (a > 1.0 - k)
            return u < 0.0 ? -1 : 1;
        return 0;
    };

    const int p = piece (u0);
    if (piece (u1) != p || piece (u2) != p)
        return false;

    const double a0 = std::abs (u0), a1 = std::abs (u1), a2 = std::abs (u2);
    double value = 0.0;
    if (p == 2 || p == -2)
    {
        value = -k - ((a0 - 1.0 - k) + (a1 - 1.0 - k) + (a2 - 1.0 - k)) / 3.0;
    }
    else if (p == 1 || p == -1)
    {
        const double e0 = a0 - 1.0 + k, e1 = a1 - 1.0 + k, e2 = a2 - 1.0 + k;
        value = -(e0 * e0 + e1 * e1 + e2 * e2 + e0 * e1 + e0 * e2 + e1 * e2) / (24.0 * k);
    }
    r = p < 0 ? -value : value;
    return true;
}

double Clipper::curve (double u, double k) noexcept
{
    return u + residual (u, k);
}

void Clipper::prepare (int numChannels)
{
    state.assign (static_cast<std::size_t> (std::max (numChannels, 1)), State {});
}

void Clipper::reset() noexcept
{
    std::fill (state.begin(), state.end(), State {});
}

void Clipper::setThreshold (double linear) noexcept
{
    const double safeLinear = std::isfinite (linear) ? linear : 1.0;
    threshold = std::max (1.0e-6, safeLinear);
    inverseThreshold = 1.0 / threshold;
}

void Clipper::setKnee (double knee) noexcept
{
    halfKnee = 0.5 * std::clamp (std::isfinite (knee) ? knee : 0.0, 0.0, 1.0);
}

void Clipper::setOrder (int order) noexcept
{
    adaaOrder = std::clamp (order, 0, 2);
}

double Clipper::processSample (int channel, double u0) noexcept
{
    auto& s = state[static_cast<std::size_t> (channel)];
    const double k = halfKnee;
    double r = 0.0;

    if (adaaOrder == 0)
    {
        r = residual (u0, k);
    }
    else if (adaaOrder == 1)
    {
        const double du = u0 - s.u1;
        r = std::abs (du) > firstOrderEpsilon ? (residual1 (u0, k) - residual1 (s.u1, k)) / du
                                              : residual (0.5 * (u0 + s.u1), k);
    }
    else
    {
        const double u1 = s.u1, u2 = s.u2;
        if (exactPieces && samePieceSecondOrder (u0, u1, u2, k, r))
        {
            s.u2 = s.u1;
            s.u1 = u0;
            return r;
        }

        auto divided = [k] (double x, double y)
        {
            const double d = x - y;
            return std::abs (d) > secondOrderEpsilon ? (residual2 (x, k) - residual2 (y, k)) / d
                                                     : residual1 (0.5 * (x + y), k);
        };

        const double span = u0 - u2;
        if (std::abs (span) > secondOrderEpsilon)
        {
            r = 2.0 / span * (divided (u0, u1) - divided (u1, u2));
        }
        else
        {
            // u0 and u2 nearly equal: the limit form from the paper, around their mean.
            const double mean = 0.5 * (u0 + u2);
            const double delta = mean - u1;
            r = std::abs (delta) > secondOrderEpsilon
                  ? 2.0 / delta * (residual1 (mean, k) + (residual2 (u1, k) - residual2 (mean, k)) / delta)
                  : residual (0.5 * (mean + u1), k);
        }
    }

    s.u2 = s.u1;
    s.u1 = u0;
    return r;
}

void Clipper::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
        return;

    const int used = std::min (numChannels, static_cast<int> (state.size()));
    for (int ch = 0; ch < used; ++ch)
    {
        float* data = channels[ch];
        for (int n = 0; n < numSamples; ++n)
        {
            float raw = data[n];
            if (! std::isfinite (raw))
            {
                raw = 0.0f;
                data[n] = 0.0f;
            }
            const double x = raw;
            const double r = processSample (ch, x * inverseThreshold);
            // Exactly the input wherever the residual is zero.
            if (r != 0.0)
                data[n] = static_cast<float> (x + threshold * r);
        }
    }
}

} // namespace keel
