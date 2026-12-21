#include "DcFilter.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace keel
{

DcFilter::Coefficients DcFilter::design (double sampleRate, double corner) noexcept
{
    // Butterworth high-pass, Q = 1/sqrt(2), bilinear transform with the corner pre-warped.
    const double safeRate = (std::isfinite (sampleRate) && sampleRate >= 8000.0) ? std::min (sampleRate, 768000.0) : 48000.0;
    const double safeCorner = std::clamp (std::isfinite (corner) ? corner : cornerHz, 1.0e-3, 0.45 * safeRate);
    constexpr double pi = 3.141592653589793;
    const double k = std::tan (pi * safeCorner / safeRate);
    const double kOverQ = std::sqrt (2.0) * k;
    const double norm = 1.0 / (1.0 + kOverQ + k * k);
    Coefficients r;
    r.b0 = norm;
    r.b1 = -2.0 * norm; // exact, so b0 + b1 + b2 is exactly zero
    r.b2 = norm;
    r.a1 = 2.0 * (k * k - 1.0) * norm;
    r.a2 = (1.0 - kOverQ + k * k) * norm;
    return r;
}

void DcFilter::prepare (double sampleRate, int numChannels)
{
    if (! std::isfinite (sampleRate) || sampleRate < 8000.0)
        sampleRate = 48000.0;
    else
        sampleRate = std::min (sampleRate, 768000.0);

    rate = sampleRate;
    c = design (sampleRate, cornerHz);
    mixStep = 1.0 / std::max (1.0, fadeSeconds * sampleRate);
    state.assign (static_cast<std::size_t> (std::max (numChannels, 1)), State {});
    mix = enabled ? 1.0 : 0.0;
}

void DcFilter::reset() noexcept
{
    std::fill (state.begin(), state.end(), State {});
    mix = enabled ? 1.0 : 0.0;
}

void DcFilter::setEnabled (bool on) noexcept
{
    if (on && mix <= 0.0)
    {
        // From fully off: start from silence, fully filtered. The first output
        // equals the input, so there is no step.
        std::fill (state.begin(), state.end(), State {});
        mix = 1.0;
    }
    // Back on mid-fade: the state is still running, and the mix ramps back up.
    enabled = on;
}

void DcFilter::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    if (mix <= 0.0 || channels == nullptr || numChannels <= 0 || numSamples <= 0)
        return; // off: untouched, bit for bit

    const double target = enabled ? 1.0 : 0.0;

    const int used = std::min (numChannels, static_cast<int> (state.size()));
    const double startMix = mix;
    double endMix = mix;

    for (int ch = 0; ch < used; ++ch)
    {
        auto& s = state[static_cast<std::size_t> (ch)];
        float* data = channels[ch];
        double m = startMix;
        for (int n = 0; n < numSamples; ++n)
        {
            const float raw = data[n];
            const double x = std::isfinite (raw) ? static_cast<double> (raw) : 0.0;
            const double y = c.b0 * x + s.s1;
            s.s1 = c.b1 * x - c.a1 * y + s.s2;
            s.s2 = c.b2 * x - c.a2 * y;

            if (m != target)
                m = enabled ? std::min (1.0, m + mixStep) : std::max (0.0, m - mixStep);

            if (! std::isfinite (y) || ! std::isfinite (s.s1) || ! std::isfinite (s.s2))
            {
                s = State {};
                data[n] = 0.0f;
                continue;
            }

            // m = 1: the filtered signal; below 1, part of what it removed fades back in.
            data[n] = static_cast<float> (m >= 1.0 ? y : x - m * (x - y));
        }
        endMix = m;
    }

    if (mix != target)
    {
        const double travelled = mixStep * numSamples;
        mix = used > 0 ? endMix : (enabled ? std::min (1.0, mix + travelled) : std::max (0.0, mix - travelled));
        if (mix <= 0.0)
        {
            mix = 0.0;
            std::fill (state.begin(), state.end(), State {});
        }
    }
}

double DcFilter::magnitudeAt (double hz) const noexcept
{
    constexpr double pi = 3.141592653589793;
    const auto z1 = std::polar (1.0, -2.0 * pi * hz / rate);
    const auto z2 = z1 * z1;
    const auto h = (c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2);
    return std::abs (h);
}

double DcFilter::phaseDegreesAt (double hz) const noexcept
{
    constexpr double pi = 3.141592653589793;
    const auto z1 = std::polar (1.0, -2.0 * pi * hz / rate);
    const auto z2 = z1 * z1;
    const auto h = (c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2);
    return std::arg (h) * 180.0 / pi;
}

} // namespace keel
