#include "DistortionMeter.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>

#if ! (defined (__GNUC__) || defined (__clang__)) && (defined (_M_X64) || defined (_M_AMD64))
 #include <emmintrin.h>
#endif

namespace keel
{

namespace
{
    // Two doubles side by side. Each lane rounds exactly as scalar code would:
    // only multiplies, adds and subtracts, in the order written.
   #if defined (__GNUC__) || defined (__clang__)
    using Pair = double __attribute__ ((vector_size (16)));
    inline Pair splat (double v) noexcept { return Pair { v, v }; }
    inline Pair make (double a, double b) noexcept { return Pair { a, b }; }
    inline double lane0 (Pair p) noexcept { return p[0]; }
    inline double lane1 (Pair p) noexcept { return p[1]; }
   #elif defined (_M_X64) || defined (_M_AMD64)
    struct Pair
    {
        __m128d m;
    };
    inline Pair operator+ (Pair p, Pair q) noexcept { return { _mm_add_pd (p.m, q.m) }; }
    inline Pair operator- (Pair p, Pair q) noexcept { return { _mm_sub_pd (p.m, q.m) }; }
    inline Pair operator* (Pair p, Pair q) noexcept { return { _mm_mul_pd (p.m, q.m) }; }
    inline Pair splat (double v) noexcept { return { _mm_set1_pd (v) }; }
    inline Pair make (double a, double b) noexcept { return { _mm_set_pd (b, a) }; }
    inline double lane0 (Pair p) noexcept { return _mm_cvtsd_f64 (p.m); }
    inline double lane1 (Pair p) noexcept { return _mm_cvtsd_f64 (_mm_unpackhi_pd (p.m, p.m)); }
   #else
    struct Pair
    {
        double a, b;
    };
    inline Pair operator+ (Pair p, Pair q) noexcept { return { p.a + q.a, p.b + q.b }; }
    inline Pair operator- (Pair p, Pair q) noexcept { return { p.a - q.a, p.b - q.b }; }
    inline Pair operator* (Pair p, Pair q) noexcept { return { p.a * q.a, p.b * q.b }; }
    inline Pair splat (double v) noexcept { return { v, v }; }
    inline Pair make (double a, double b) noexcept { return { a, b }; }
    inline double lane0 (Pair p) noexcept { return p.a; }
    inline double lane1 (Pair p) noexcept { return p.b; }
   #endif

    inline Pair load (const double* lanes) noexcept { return make (lanes[0], lanes[1]); }
    inline void store (Pair p, double* lanes) noexcept
    {
        lanes[0] = lane0 (p);
        lanes[1] = lane1 (p);
    }
}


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
    if (! std::isfinite (sampleRate) || sampleRate < 8000.0)
        sampleRate = 48000.0;
    else
        sampleRate = std::min (sampleRate, 768000.0);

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
        c.state.fill ({});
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
    if (reference == nullptr || output == nullptr || numChannels <= 0 || numSamples <= 0)
        return;

    const int channels = std::min (numChannels, channelCount);
    int i = 0;

    // Skipped entirely, filters included, so they only ever see lined-up audio.
    if (pausedSamples > 0)
    {
        const auto skip = static_cast<int> (std::min<std::int64_t> (pausedSamples, numSamples));
        pausedSamples -= skip;
        i = skip;
    }

    while (i < numSamples)
    {
        const int n = static_cast<int> (std::min<std::size_t> (hopLength - samplesInHop, static_cast<std::size_t> (numSamples - i)));
        // Two channels at a time: four independent filter chains keep the
        // processor busy while each waits on its own feedback.
        int ch = 0;
        for (; ch + 1 < channels; ch += 2)
            processChannels<2> (reference, output, ch, i, n);
        if (ch < channels)
            processChannels<1> (reference, output, ch, i, n);
        samplesInHop += static_cast<std::size_t> (n);
        i += n;
        if (samplesInHop == hopLength)
            finishHop();
    }
}

template <int count>
void DistortionMeter::processChannels (const float* const* reference, const float* const* output, int firstChannel, int offset, int n) noexcept
{
    // The coefficients, the same in both lanes.
    Pair b0[bandSections], b1[bandSections], b2[bandSections], a1[bandSections], a2[bandSections];
    for (int k = 0; k < bandSections; ++k)
    {
        const auto& s = band[static_cast<std::size_t> (k)];
        b0[k] = splat (s.b0);
        b1[k] = splat (s.b1);
        b2[k] = splat (s.b2);
        a1[k] = splat (s.a1);
        a2[k] = splat (s.a2);
    }

    Channel* c[count];
    const float* x[count];
    const float* y[count];
    double g0[count];
    Pair state[count][2 * bandSections];
    double xx[count], ee[count], ex[count], yy[count];
    for (int j = 0; j < count; ++j)
    {
        c[j] = &channelState[static_cast<std::size_t> (firstChannel + j)];
        x[j] = reference[firstChannel + j] + offset;
        y[j] = output[firstChannel + j] + offset;
        g0[j] = c[j]->previousGain;
        for (int k = 0; k < 2 * bandSections; ++k)
            state[j][k] = load (c[j]->state[static_cast<std::size_t> (k)].v);
        xx[j] = ee[j] = ex[j] = yy[j] = 0.0;
    }

    for (int t = 0; t < n; ++t)
    {
        for (int j = 0; j < count; ++j)
        {
            const double rx = std::isfinite (x[j][t]) ? static_cast<double> (x[j][t]) : 0.0;
            const double ry = std::isfinite (y[j][t]) ? static_cast<double> (y[j][t]) : 0.0;
            Pair v = make (rx, ry);
            for (int k = 0; k < bandSections; ++k)
            {
                Pair& s1 = state[j][2 * k];
                Pair& s2 = state[j][2 * k + 1];
                const Pair out = b0[k] * v + s1; // transposed direct form II
                s1 = b1[k] * v - a1[k] * out + s2;
                s2 = b2[k] * v - a2[k] * out;
                v = out;
            }
            const double a = lane0 (v), b = lane1 (v);
            if (! std::isfinite (a) || ! std::isfinite (b))
            {
                for (int k = 0; k < 2 * bandSections; ++k)
                    state[j][k] = splat (0.0);
                continue;
            }
            const double e = b - g0[j] * a;
            xx[j] += a * a;
            ee[j] += e * e;
            ex[j] += e * a;
            yy[j] += b * b;
        }
    }

    for (int j = 0; j < count; ++j)
    {
        for (int k = 0; k < 2 * bandSections; ++k)
            store (state[j][k], c[j]->state[static_cast<std::size_t> (k)].v);
        c[j]->sums.xx += xx[j];
        c[j]->sums.ee += ee[j];
        c[j]->sums.ex += ex[j];
        c[j]->sums.yy += yy[j];
    }
}

void DistortionMeter::finishHop() noexcept
{
    double residual = 0.0, fitted = 0.0, outputPower = 0.0;
    for (auto& c : channelState)
    {
        auto& s = c.sums;
        if (std::isfinite (s.xx) && s.xx > 0.0 && std::isfinite (s.ex) && std::isfinite (s.ee))
        {
            // Best gain g = g0 + ex / xx; what's left: ee - ex^2 / xx.
            const double delta = s.ex / s.xx;
            const double gain = c.previousGain + delta;
            if (std::isfinite (gain))
            {
                fitted += gain * gain * s.xx;
                residual += std::max (0.0, s.ee - s.ex * delta);
                c.previousGain = gain;
            }
        }
        else if (std::isfinite (s.ee))
            residual += s.ee;
        if (std::isfinite (s.yy))
            outputPower += s.yy;
        s = {};
    }
    samplesInHop = 0;

    const double meanSquare = outputPower / (static_cast<double> (hopLength) * static_cast<double> (channelState.size()));
    if (! std::isfinite (meanSquare) || meanSquare < gateMeanSquare || ! std::isfinite (residual) || ! std::isfinite (fitted))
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
