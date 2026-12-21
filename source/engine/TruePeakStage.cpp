#include "TruePeakStage.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace keel
{

double TruePeakStage::marginFor (int detectFactor) noexcept
{
    if (detectFactor <= 1)
        return 1.0;

    const double sigma = 2.0 * std::numbers::pi * bandwidth;
    // A hair more for the kernel's finite stopband (100 dB: well under 0.001 dB).
    return std::cos (sigma / (2.0 * detectFactor)) * (1.0 - 1.0e-4);
}

double TruePeakStage::tightErrorFor (int detectFactor, bool endInterval) noexcept
{
    if (detectFactor <= 1)
        return 0.0;

    const double sigmaH = 2.0 * std::numbers::pi * bandwidth / detectFactor;
    const double nodePolynomial = endInterval ? 1.0 : 9.0 / 16.0; // max |u(u-1)(u-2)(u-3)| over the interval
    const double h4 = sigmaH * sigmaH * sigmaH * sigmaH;
    // Plus the same allowance as marginFor() for the kernel's finite stopband.
    return nodePolynomial * h4 / 24.0 + 1.0e-4;
}

double TruePeakStage::tightMarginFor (int detectFactor) noexcept
{
    return 1.0 - tightErrorFor (detectFactor, true);
}

double TruePeakStage::cubicPeak (double a, double b, double c, double d, double u0, double u1) noexcept
{
    const double c0 = b;
    const double c1 = -a / 3.0 - 0.5 * b + c - d / 6.0;
    const double c2 = 0.5 * (a + c) - b;
    const double c3 = (d - a) / 6.0 + 0.5 * (b - c);
    const auto at = [&] (double u) { return std::abs (c0 + u * (c1 + u * (c2 + u * c3))); };

    double peak = std::max (at (u0), at (u1));
    const auto consider = [&] (double u)
    {
        if (u > u0 && u < u1)
            peak = std::max (peak, at (u));
    };

    // p'(u) = c1 + 2 c2 u + 3 c3 u^2.
    const double qa = 3.0 * c3, qb = 2.0 * c2, qc = c1;
    if (qa == 0.0)
    {
        if (qb != 0.0)
            consider (-qc / qb);
        return peak;
    }
    const double discriminant = qb * qb - 4.0 * qa * qc;
    if (discriminant < 0.0)
        return peak;
    const double q = -0.5 * (qb + std::copysign (std::sqrt (discriminant), qb));
    consider (q / qa);
    if (q != 0.0)
        consider (qc / q);
    return peak;
}

void TruePeakStage::prepare (double sampleRate, int numChannels, int maxBlockSize, int detectFactor, double maxHoldSeconds)
{
    if (! std::isfinite (sampleRate) || sampleRate < 8000.0)
        sampleRate = 48000.0;
    else
        sampleRate = std::min (sampleRate, 768000.0);

    factor = std::max (detectFactor, 1);
    channelCount = std::max (numChannels, 1);
    maxBlock = std::max (maxBlockSize, 1);
    margin = marginFor (factor);

    if (factor > 1)
    {
        detector.prepare (channelCount, factor, tapsPerPhase, attenuationDb);
        detectorDelay = detector.getLatencySamples();
        spread = spreadSamples;
    }
    else
    {
        detectorDelay = 0;
        spread = 0;
    }

    spreadMinimum.prepare (2 * static_cast<std::size_t> (spread) + 1);
    delayLength = detectorDelay + spread;
    delay.assign (static_cast<std::size_t> (channelCount), std::vector<float> (static_cast<std::size_t> (std::max (delayLength, 1)), 0.0f));
    gainLimit.assign (static_cast<std::size_t> (maxBlock), 1.0f);
    grid.assign (static_cast<std::size_t> (factor) + 1, 0.0);
    if (factor >= 3)
    {
        middleScale = 1.0 / (1.0 - tightErrorFor (factor, false));
        endScale = 1.0 / (1.0 - tightErrorFor (factor, true));
    }
    else
    {
        middleScale = endScale = 1.0;
    }

    limiter.prepare (sampleRate, channelCount, lookaheadSeconds, maxHoldSeconds);
    applyLimiterSettings();
    reset();
}

void TruePeakStage::reset() noexcept
{
    detector.reset();
    spreadMinimum.reset();
    limiter.reset();
    for (auto& line : delay)
        std::fill (line.begin(), line.end(), 0.0f);
    delayWrite = 0;
}

void TruePeakStage::setCeiling (double linearCeiling) noexcept
{
    const double safeCeiling = std::isfinite (linearCeiling) ? linearCeiling : 1.0;
    const double clamped = std::max (1.0e-6, safeCeiling);
    if (clamped == ceiling)
        return;
    ceiling = clamped;
    applyLimiterSettings();
}

void TruePeakStage::setLowEndHold (double amount) noexcept
{
    const double safeAmount = std::isfinite (amount) ? amount : 0.0;
    if (safeAmount == lowEndHold)
        return;
    lowEndHold = safeAmount;
    applyLimiterSettings();
}

void TruePeakStage::setTight (bool shouldBeTight) noexcept
{
    tight = shouldBeTight;
}

void TruePeakStage::applyLimiterSettings() noexcept
{
    PeakLimiter::Settings settings;
    settings.ceiling = ceiling;
    settings.attackSeconds = lookaheadSeconds;
    settings.holdSeconds = 0.0;
    settings.releaseSeconds = releaseSeconds;
    settings.lowEndHold = lowEndHold;
    limiter.setSettings (settings);
}

float TruePeakStage::tightPeak (int channel, float x, double floor) noexcept
{
    // A 4-point cubic fit requires at least 4 grid nodes (factor >= 3).
    if (factor < 3)
        return detector.push (channel, x);

    // Grid points 0 .. factor - 1 of this sample interval, and point factor (the
    // next sample). The first and last intervals take their four nodes from
    // inside that range, so nothing carries over from the previous sample (and
    // switching tight mode on needs no history).
    double* g = grid.data();
    detector.push (channel, x, g);
    g[factor] = detector.nextGridStart (channel);

    // Only a bound above `floor` matters (the caller's target, or a peak already
    // found). A cubic on an interval stays within its Bezier control values,
    // p(0), p(0) + p'(0)/3, p(1) - p'(1)/3 and p(1), so an interval whose control
    // values are all under the floor can be skipped without solving for its maximum.
    // Every interval's bound is at least its larger end times its scale, so the
    // largest grid value (times the smaller scale) is a floor too: usually only
    // the interval or two at a crest are left to solve.
    double gridPeak = 0.0;
    for (int j = 0; j <= factor; ++j)
        gridPeak = std::max (gridPeak, std::abs (g[j]));
    double bound = std::max (floor, middleScale * gridPeak);
    for (int j = 0; j < factor; ++j)
    {
        // Nodes g[n] .. g[n + 3] at u = -1 .. 2; the interval [g[j], g[j + 1]] is
        // [u0, u0 + 1]: the middle one, or an end one for the first and last intervals.
        const bool first = j == 0, lastInterval = j + 1 == factor;
        const int n = first ? 0 : (lastInterval ? j - 2 : j - 1);
        const double a = g[n], b = g[n + 1], c = g[n + 2], d = g[n + 3];
        const double scale = first || lastInterval ? endScale : middleScale;

        // A cheaper test first, which skips only what the hull test below would
        // skip too: each control value is a fixed mix of the four nodes, whose
        // weights sum in magnitude to at most 4/3 (middle interval) or 2 (end
        // ones), so the hull is at most that times the largest node. The small
        // allowance covers the hull's own rounding, so the result is bit for bit
        // the same with or without this test.
        const double largestNode = std::max (std::max (std::abs (a), std::abs (b)), std::max (std::abs (c), std::abs (d)));
        const double hullWeight = first || lastInterval ? 2.0 : 4.0 / 3.0;
        if (scale * hullWeight * (1.0 + 1.0e-12) * largestNode <= bound)
            continue;

        const double u0 = static_cast<double> (j - n - 1);

        // Slopes at the interval's ends, per grid step, from the same cubic.
        const double c1 = -a / 3.0 - 0.5 * b + c - d / 6.0;
        const double c2 = 0.5 * (a + c) - b;
        const double c3 = (d - a) / 6.0 + 0.5 * (b - c);
        const double start = g[j], end = g[j + 1];
        const double slopeStart = c1 + u0 * (2.0 * c2 + 3.0 * c3 * u0);
        const double slopeEnd = c1 + (u0 + 1.0) * (2.0 * c2 + 3.0 * c3 * (u0 + 1.0));
        const double hull = std::max (std::max (std::abs (start), std::abs (end)),
                                      std::max (std::abs (start + slopeStart / 3.0), std::abs (end - slopeEnd / 3.0)));
        if (scale * hull <= bound)
            continue;

        bound = std::max (bound, scale * cubicPeak (a, b, c, d, u0, u0 + 1.0));
    }
    return static_cast<float> (bound);
}

int TruePeakStage::getLatencySamples() const noexcept
{
    return delayLength + limiter.getLatencySamples();
}

void TruePeakStage::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
        return;

    const int used = std::min (numChannels, channelCount);

    if (factor <= 1)
    {
        limiter.process (channels, used, numSamples);
        return;
    }

    const bool useTight = tight && factor >= 3;
    const auto target = static_cast<float> (useTight ? ceiling : ceiling * margin);
    const auto window = 2 * static_cast<std::size_t> (spread);

    for (int start = 0; start < numSamples; start += maxBlock)
    {
        const int count = std::min (maxBlock, numSamples - start);

        for (int i = 0; i < count; ++i)
        {
            const int n = start + i;
            float peak = 0.0f;
            for (int ch = 0; ch < used; ++ch)
            {
                const float raw = channels[ch][n];
                const float x = std::isfinite (raw) ? raw : 0.0f;
                if (useTight)
                    peak = std::max (peak, tightPeak (ch, x, std::max (static_cast<double> (peak), static_cast<double> (target))));
                else
                    peak = std::max (peak, detector.push (ch, x));

                // The audio lines up with the middle of the spread window.
                auto& line = delay[static_cast<std::size_t> (ch)];
                channels[ch][n] = line[static_cast<std::size_t> (delayWrite)];
                line[static_cast<std::size_t> (delayWrite)] = x;
            }
            delayWrite = (delayWrite + 1) % delayLength;

            const float needed = (std::isfinite (peak) && peak > target) ? target / peak : 1.0f;
            gainLimit[static_cast<std::size_t> (i)] = spreadMinimum.push (needed, window);
        }

        float* pointers[16];
        const int pointerCount = std::min (used, 16);
        for (int ch = 0; ch < pointerCount; ++ch)
            pointers[ch] = channels[ch] + start;
        limiter.process (pointers, pointerCount, count, gainLimit.data());
    }
}

} // namespace keel
