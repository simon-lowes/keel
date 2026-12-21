#include "Dither.h"

#include <algorithm>
#include <cmath>

namespace keel
{

void Dither::prepare (double sampleRate) noexcept
{
    hearingTaps = designHearingFilter (sampleRate);
    reset();
}

void Dither::reset() noexcept
{
    for (std::size_t ch = 0; ch < state.size(); ++ch)
        state[ch] = 0x9e3779b9u ^ static_cast<std::uint32_t> (ch * 0x85ebca6bu + 1u);
    error.fill (0.0);
    for (auto& h : history)
        h.fill (0.0);
    historyPos.fill (0);
}

void Dither::setShape (Shape newShape) noexcept
{
    if (newShape == shape)
        return;
    // Into or out of Hearing: a fresh start, so no error from another shape is fed
    // back through it. Between flat and Gentle the error carries on as it always did.
    if (newShape == Shape::hearing || shape == Shape::hearing)
    {
        error.fill (0.0);
        for (auto& h : history)
            h.fill (0.0);
    }
    shape = newShape;
}

double Dither::thresholdInQuietDb (double frequency) noexcept
{
    const double k = std::max (frequency, 10.0) / 1000.0;
    return 3.64 * std::pow (k, -0.8) - 6.5 * std::exp (-0.6 * (k - 3.3) * (k - 3.3)) + 1.0e-3 * k * k * k * k;
}

std::array<double, Dither::hearingOrder> Dither::designHearingFilter (double sampleRate) noexcept
{
    if (! std::isfinite (sampleRate) || sampleRate < 8000.0)
        sampleRate = 48000.0;
    else
        sampleRate = std::min (sampleRate, 768000.0);

    constexpr int gridSize = 2048;
    constexpr double pi = 3.141592653589793;

    // The weighting's floor: the threshold's minimum below Nyquist.
    double lowest = 1.0e9;
    for (int i = 0; i <= gridSize; ++i)
        lowest = std::min (lowest, thresholdInQuietDb (0.5 * sampleRate * i / gridSize));

    // Autocorrelation of W (a real, even spectrum): r_k = mean of W(w) cos(k w) over [0, pi].
    std::array<double, hearingOrder + 1> r {};
    for (int i = 0; i <= gridSize; ++i)
    {
        const double w = pi * i / gridSize;
        const double t = std::min (thresholdInQuietDb (0.5 * sampleRate * i / gridSize), lowest + hearingRangeDb);
        const double weight = std::pow (10.0, -(t - lowest) / 10.0) * ((i == 0 || i == gridSize) ? 0.5 : 1.0);
        for (int k = 0; k <= hearingOrder; ++k)
            r[static_cast<std::size_t> (k)] += weight * std::cos (k * w);
    }

    // Levinson-Durbin: a[0] = 1, a[1..p] the prediction-error filter.
    std::array<double, hearingOrder + 1> a {}, previous {};
    a[0] = 1.0;
    double power = r[0];
    for (int i = 1; i <= hearingOrder; ++i)
    {
        double acc = r[static_cast<std::size_t> (i)];
        for (int j = 1; j < i; ++j)
            acc += a[static_cast<std::size_t> (j)] * r[static_cast<std::size_t> (i - j)];
        const double reflection = -acc / power;
        previous = a;
        for (int j = 1; j < i; ++j)
            a[static_cast<std::size_t> (j)] = previous[static_cast<std::size_t> (j)] + reflection * previous[static_cast<std::size_t> (i - j)];
        a[static_cast<std::size_t> (i)] = reflection;
        power *= 1.0 - reflection * reflection;
    }

    std::array<double, hearingOrder> taps {};
    for (int k = 0; k < hearingOrder; ++k)
        taps[static_cast<std::size_t> (k)] = a[static_cast<std::size_t> (k + 1)];
    return taps;
}

void Dither::setBits (int bits) noexcept
{
    const int newBits = bits <= 0 ? 0 : std::clamp (bits, 8, 24);
    if (newBits != wordBits)
    {
        wordBits = newBits;
        lsb = lsbFor (wordBits);
        reset();
    }
}

double Dither::lsbFor (int bits) noexcept
{
    return bits <= 0 ? 0.0 : std::ldexp (1.0, 1 - bits); // full scale +-1 is 2^bits levels
}

double Dither::nextUniform (int channel) noexcept
{
    auto& x = state[static_cast<std::size_t> (channel)];
    if (x == 0)
        x = 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return (static_cast<double> (x) + 0.5) / 4294967296.0 - 0.5; // (-0.5, 0.5)
}

void Dither::process (float* const* channels, int numChannels, int numSamples, double ceiling) noexcept
{
    if (wordBits == 0 || channels == nullptr || numChannels <= 0 || numSamples <= 0)
        return;

    // The largest level on the grid at or under the ceiling.
    const double safeCeiling = std::isfinite (ceiling) ? std::max (0.0, ceiling) : 1.0;
    const double top = std::max (0.0, std::floor (safeCeiling / lsb) * lsb);
    const int used = std::min (numChannels, maxChannels);

    if (shape == Shape::hearing)
    {
        processHearing (channels, used, numSamples, top);
        return;
    }

    const bool shaping = shape == Shape::gentle;
    for (int ch = 0; ch < used; ++ch)
    {
        float* x = channels[ch];
        double& e = error[static_cast<std::size_t> (ch)];
        for (int i = 0; i < numSamples; ++i)
        {
            const double sample = std::isfinite (x[i]) ? static_cast<double> (x[i]) : 0.0;
            if (! std::isfinite (e))
                e = 0.0;
            const double wanted = sample - (shaping ? e : 0.0);
            const double tpdf = (nextUniform (ch) + nextUniform (ch)) * lsb;
            double y = std::round ((wanted + tpdf) / lsb) * lsb;
            y = std::isfinite (y) ? std::clamp (y, -top, top) : 0.0;
            // Bounded, so a clamp can never wind the feedback up.
            const double err = y - wanted;
            e = std::isfinite (err) ? std::clamp (err, -1.5 * lsb, 1.5 * lsb) : 0.0;
            x[i] = static_cast<float> (y);
        }
    }
}

void Dither::processHearing (float* const* channels, int numChannels, int numSamples, double top) noexcept
{
    const double limit = hearingFeedbackLimitLsb * lsb;
    for (int ch = 0; ch < numChannels; ++ch)
    {
        float* x = channels[ch];
        auto& past = history[static_cast<std::size_t> (ch)];
        int& pos = historyPos[static_cast<std::size_t> (ch)];
        for (int i = 0; i < numSamples; ++i)
        {
            // Noise = e_n + sum h_k e_(n-k): aim for x plus the filtered past error.
            double feedback = 0.0;
            for (int k = 0; k < hearingOrder; ++k)
                feedback += hearingTaps[static_cast<std::size_t> (k)] * past[static_cast<std::size_t> ((pos + k) % hearingOrder)];
            if (! std::isfinite (feedback))
            {
                past.fill (0.0);
                feedback = 0.0;
            }
            else
            {
                feedback = std::clamp (feedback, -limit, limit);
            }

            const double sample = std::isfinite (x[i]) ? static_cast<double> (x[i]) : 0.0;
            const double wanted = sample + feedback;
            const double tpdf = (nextUniform (ch) + nextUniform (ch)) * lsb;
            double y = std::round ((wanted + tpdf) / lsb) * lsb;
            y = std::isfinite (y) ? std::clamp (y, -top, top) : 0.0;

            pos = (pos + hearingOrder - 1) % hearingOrder;
            const double err = y - wanted;
            past[static_cast<std::size_t> (pos)] = std::isfinite (err) ? std::clamp (err, -1.5 * lsb, 1.5 * lsb) : 0.0;
            x[i] = static_cast<float> (y);
        }
    }
}

} // namespace keel
