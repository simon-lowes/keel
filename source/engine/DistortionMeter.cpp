#include "DistortionMeter.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>

namespace keel
{

std::array<DistortionMeter::Biquad, DistortionMeter::bandSections> DistortionMeter::bandLimit() noexcept
{
    // Each section: the bilinear transform of a second-order analogue low-pass
    // with the corner pre-warped, Q from the Butterworth pole angles.
    std::array<Biquad, bandSections> sections {};
    const double w = 2.0 * std::numbers::pi * bandEdge;
    const double cosW = std::cos (w), sinW = std::sin (w);
    constexpr int order = 2 * bandSections;
    for (int k = 0; k < bandSections; ++k)
    {
        const double theta = std::numbers::pi * (2.0 * k + 1.0) / (2.0 * order);
        const double q = 1.0 / (2.0 * std::cos (theta));
        const double alpha = sinW / (2.0 * q);
        const double a0 = 1.0 + alpha;
        auto& s = sections[static_cast<std::size_t> (k)];
        s.b0 = (1.0 - cosW) / 2.0 / a0;
        s.b1 = (1.0 - cosW) / a0;
        s.b2 = s.b0;
        s.a1 = -2.0 * cosW / a0;
        s.a2 = (1.0 - alpha) / a0;
    }
    return sections;
}

double DistortionMeter::bandMagnitudeAt (double hz) const noexcept
{
    const std::complex<double> z = std::polar (1.0, -2.0 * std::numbers::pi * hz / rate); // z^-1
    std::complex<double> h = 1.0;
    for (const auto& s : band)
        h *= (s.b0 + s.b1 * z + s.b2 * z * z) / (1.0 + s.a1 * z + s.a2 * z * z);
    return std::abs (h);
}

void DistortionMeter::prepare (double sampleRate, int numChannels)
{
    rate = sampleRate;
    channelCount = std::max (numChannels, 1);
    hopLength = static_cast<std::size_t> (std::max (1L, std::lround (hopSeconds * sampleRate)));
    gateMeanSquare = std::pow (10.0, gateDb / 10.0);
    band = bandLimit();
    channelState.assign (static_cast<std::size_t> (channelCount), {});
    reset();
}

void DistortionMeter::reset() noexcept
{
    std::fill (channelState.begin(), channelState.end(), Channel {});
    samplesInHop = 0;
    pausedSamples = 0;
    hopResidual.fill (0.0);
    hopFit.fill (0.0);
    hopWrite = 0;
    recentResidual = recentFit = 0.0;
    resetOverall();
}

void DistortionMeter::resetOverall() noexcept
{
    overallResidual = overallFit = 0.0;
}

void DistortionMeter::pause (int samples) noexcept
{
    // The filters restart from silence too: their memory holds misaligned audio.
    for (auto& c : channelState)
    {
        c.sums = {};
        c.xState.fill (0.0);
        c.yState.fill (0.0);
    }
    samplesInHop = 0;
    pausedSamples = std::max<std::int64_t> (pausedSamples, std::max (samples, 0));
}

double DistortionMeter::toDb (double residual, double fitted) noexcept
{
    if (residual <= 0.0)
        return -std::numeric_limits<double>::infinity();
    if (fitted <= 0.0)
        return std::numeric_limits<double>::infinity();
    return 10.0 * std::log10 (residual / fitted);
}

void DistortionMeter::process (const float* const* reference, const float* const* output, int numChannels, int numSamples) noexcept
{
    const int channels = std::min (numChannels, channelCount);
    int i = 0;

    // Skipped entirely, filters included, so they only ever see lined-up audio.
    if (pausedSamples > 0)
    {
        const auto skip = static_cast<int> (std::min<std::int64_t> (pausedSamples, numSamples));
        pausedSamples -= skip;
        i = skip;
    }

    auto filter = [this] (std::array<double, 2 * bandSections>& state, double v) noexcept
    {
        for (int k = 0; k < bandSections; ++k)
        {
            const auto& s = band[static_cast<std::size_t> (k)];
            double& s1 = state[static_cast<std::size_t> (2 * k)];
            double& s2 = state[static_cast<std::size_t> (2 * k + 1)];
            const double y = s.b0 * v + s1; // transposed direct form II
            s1 = s.b1 * v - s.a1 * y + s2;
            s2 = s.b2 * v - s.a2 * y;
            v = y;
        }
        return v;
    };

    while (i < numSamples)
    {
        const int n = static_cast<int> (std::min<std::size_t> (hopLength - samplesInHop, static_cast<std::size_t> (numSamples - i)));
        for (int ch = 0; ch < channels; ++ch)
        {
            auto& c = channelState[static_cast<std::size_t> (ch)];
            const float* x = reference[ch] + i;
            const float* y = output[ch] + i;
            const double g0 = c.previousGain;
            double xx = 0.0, ee = 0.0, ex = 0.0, yy = 0.0;
            for (int k = 0; k < n; ++k)
            {
                const double a = filter (c.xState, x[k]);
                const double b = filter (c.yState, y[k]);
                const double e = b - g0 * a;
                xx += a * a;
                ee += e * e;
                ex += e * a;
                yy += b * b;
            }
            c.sums.xx += xx;
            c.sums.ee += ee;
            c.sums.ex += ex;
            c.sums.yy += yy;
        }
        samplesInHop += static_cast<std::size_t> (n);
        i += n;
        if (samplesInHop == hopLength)
            finishHop();
    }
}

void DistortionMeter::finishHop() noexcept
{
    double residual = 0.0, fitted = 0.0, outputPower = 0.0;
    for (auto& c : channelState)
    {
        auto& s = c.sums;
        if (s.xx > 0.0)
        {
            // Best gain g = g0 + ex / xx; what's left: ee - ex^2 / xx.
            const double delta = s.ex / s.xx;
            const double gain = c.previousGain + delta;
            fitted += gain * gain * s.xx;
            residual += std::max (0.0, s.ee - s.ex * delta);
            c.previousGain = gain;
        }
        else
            residual += s.ee;
        outputPower += s.yy;
        s = {};
    }
    samplesInHop = 0;

    const double meanSquare = outputPower / (static_cast<double> (hopLength) * static_cast<double> (channelState.size()));
    if (meanSquare < gateMeanSquare)
        residual = fitted = 0.0; // silence: no reading
    else
    {
        overallResidual += residual;
        overallFit += fitted;
    }

    hopResidual[hopWrite] = residual;
    hopFit[hopWrite] = fitted;
    hopWrite = (hopWrite + 1) % recentHops;

    recentResidual = recentFit = 0.0;
    for (std::size_t h = 0; h < static_cast<std::size_t> (recentHops); ++h)
    {
        recentResidual += hopResidual[h];
        recentFit += hopFit[h];
    }
}

} // namespace keel
