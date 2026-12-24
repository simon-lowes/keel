#include "Resampler.h"

#include "FirDesign.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace keel
{

Resampler::Resampler (double fromRate, double toRate)
    : from (std::max<std::int64_t> (1, std::llround (fromRate))), to (std::max<std::int64_t> (1, std::llround (toRate)))
{
    if (from == to)
        return;

    // In input samples; stretched when going down, so the cut-off is always the lower rate's.
    const double scale = std::min (1.0, static_cast<double> (to) / static_cast<double> (from));
    const double cutoff = 0.475 * scale;
    halfWidth = crossings / scale;
    stepsPerSample = stepsPerCrossing * scale;

    const double beta = fir::kaiserBeta (100.0), window0 = fir::besselI0 (beta);
    constexpr int steps = crossings * stepsPerCrossing;
    kernel.resize (steps + 2, 0.0f);
    for (int i = 0; i <= steps; ++i)
    {
        const double x = i / stepsPerSample, r = static_cast<double> (i) / steps;
        const double angle = 2.0 * std::numbers::pi * cutoff * x;
        const double sinc = i == 0 ? 1.0 : std::sin (angle) / angle;
        kernel[static_cast<std::size_t> (i)] = static_cast<float> (2.0 * cutoff * sinc * fir::besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / window0);
    }

    // Silence before the start.
    const auto before = static_cast<std::size_t> (std::ceil (halfWidth)) + 1;
    for (auto& channel : history)
        channel.assign (before, 0.0f);
    historyStart = -static_cast<std::int64_t> (before);
}

void Resampler::process (const float* left, const float* right, std::size_t count, Stereo& output)
{
    if (from == to)
    {
        output[0].insert (output[0].end(), left, left + count);
        output[1].insert (output[1].end(), right, right + count);
        return;
    }

    history[0].insert (history[0].end(), left, left + count);
    history[1].insert (history[1].end(), right, right + count);
    const std::int64_t end = historyStart + static_cast<std::int64_t> (history[0].size());

    std::int64_t first = historyStart;
    for (;; ++nextOutput)
    {
        // Whole and fractional input time, exact however long it runs.
        const std::int64_t whole = nextOutput * from / to;
        const double fraction = static_cast<double> (nextOutput * from % to) / static_cast<double> (to);
        first = whole + static_cast<std::int64_t> (std::ceil (fraction - halfWidth));
        const std::int64_t last = whole + static_cast<std::int64_t> (std::floor (fraction + halfWidth));
        if (last >= end)
            break;

        double sumLeft = 0.0, sumRight = 0.0;
        const float* l = history[0].data() + (first - historyStart);
        const float* r = history[1].data() + (first - historyStart);
        const auto taps = static_cast<std::size_t> (last - first + 1);
        double x = static_cast<double> (first - whole) - fraction;
        for (std::size_t i = 0; i < taps; ++i, x += 1.0)
        {
            const double at = std::abs (x) * stepsPerSample;
            const auto index = std::min (static_cast<std::size_t> (at), kernel.size() - 2);
            const double part = at - static_cast<double> (index);
            const double k = kernel[index] + part * (static_cast<double> (kernel[index + 1]) - kernel[index]);
            sumLeft += k * l[i];
            sumRight += k * r[i];
        }
        output[0].push_back (static_cast<float> (sumLeft));
        output[1].push_back (static_cast<float> (sumRight));
    }

    // Drop what no later output needs, in good-sized pieces.
    const auto spent = static_cast<std::size_t> (std::max<std::int64_t> (0, first - historyStart));
    if (spent > 8192)
    {
        for (auto& channel : history)
            channel.erase (channel.begin(), channel.begin() + static_cast<std::ptrdiff_t> (spent));
        historyStart += static_cast<std::int64_t> (spent);
    }
}

} // namespace keel
