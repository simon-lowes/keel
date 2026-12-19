#include "Oversampler.h"

#include "FirDesign.h"

#include <algorithm>
#include <bit>

namespace keel
{

namespace
{
    // Half-lengths (K, for 4K - 1 taps) of each stage, first stage first, and the
    // stopband attenuation they're designed for.
    constexpr std::array<std::size_t, Oversampler::maxStages> stageHalfLengths { 52, 10, 7, 6, 7 };
    constexpr double stageAttenuationDb = 140.0;
}

//==============================================================================
void Oversampler::Line::prepare (std::size_t newKeep, std::size_t maxCount)
{
    keep = newKeep;
    data.assign (keep + maxCount, 0.0);
}

void Oversampler::Line::clear() noexcept
{
    std::fill (data.begin(), data.end(), 0.0);
}

double* Oversampler::Line::append (const double* in, int count, std::size_t stride, std::size_t offset) noexcept
{
    double* d = data.data() + keep;
    for (int i = 0; i < count; ++i)
        d[i] = in[static_cast<std::size_t> (i) * stride + offset];
    return data.data();
}

void Oversampler::Line::shift (int count) noexcept
{
    // Keep the last `keep` values for the next block.
    std::copy (data.begin() + count, data.begin() + count + static_cast<std::ptrdiff_t> (keep), data.begin());
}

//==============================================================================
void Oversampler::Stage::design (std::size_t k, double attenuationDb)
{
    halfLength = k;
    const std::size_t length = 4 * k - 1;
    auto taps = fir::windowedSincLowpass (length, 0.25, attenuationDb, 1.0);

    // Exact half-band structure: centre one half (at 2K - 1), even offsets from it
    // zero, and the odd offsets scaled to sum to one half so the DC gain is exactly one.
    double sideSum = 0.0;
    for (std::size_t n = 0; n < length; n += 2)
        sideSum += taps[n];

    std::vector<double> side; // taps at n = 0, 2, ..., 4K - 2
    for (std::size_t n = 0; n < length; n += 2)
        side.push_back (taps[n] * 0.5 / sideSum);

    upTaps.assign (side.size(), 0.0);
    downTaps.assign (side.size(), 0.0);
    for (std::size_t j = 0; j < side.size(); ++j)
    {
        // Windows run oldest to newest; side[i] multiplies x[m - i].
        upTaps[j] = 2.0 * side[side.size() - 1 - j];
        downTaps[j] = side[side.size() - 1 - j];
    }
}

void Oversampler::Stage::prepare (int numChannels, int maxInputCount)
{
    const auto channels = static_cast<std::size_t> (numChannels);
    const auto maxCount = static_cast<std::size_t> (std::max (maxInputCount, 1));
    upLine.assign (channels, {});
    downEven.assign (channels, {});
    downOdd.assign (channels, {});
    for (std::size_t ch = 0; ch < channels; ++ch)
    {
        upLine[ch].prepare (2 * halfLength - 1, maxCount);
        downEven[ch].prepare (2 * halfLength - 1, maxCount);
        downOdd[ch].prepare (halfLength, maxCount);
    }
}

void Oversampler::Stage::clear() noexcept
{
    for (auto& l : upLine)
        l.clear();
    for (auto& l : downEven)
        l.clear();
    for (auto& l : downOdd)
        l.clear();
}

// Four outputs at a time, one lane each. Every lane adds its terms in tap order,
// exactly as one output at a time would, so the result is bit for bit the same;
// the lanes only run side by side. (GCC's loop vectoriser would interleave tap
// pairs and shuffle; the straight-line form is faster.)
#if defined(__GNUC__) && ! defined(__clang__)
 #define KEEL_STRAIGHT_LANES __attribute__ ((optimize ("no-tree-loop-vectorize")))
#else
 #define KEEL_STRAIGHT_LANES
#endif

namespace
{
    KEEL_STRAIGHT_LANES void convolve (const double* coefficients, std::size_t taps, const double* x,
                                       const double* start, std::size_t startStride, double startScale,
                                       double* out, std::size_t outStride, int count) noexcept
    {
        int i = 0;
        for (; i + 4 <= count; i += 4)
        {
            const auto n = static_cast<std::size_t> (i);
            double s0 = startScale * start[n * startStride];
            double s1 = startScale * start[(n + 1) * startStride];
            double s2 = startScale * start[(n + 2) * startStride];
            double s3 = startScale * start[(n + 3) * startStride];
            const double* w = x + n;
            for (std::size_t j = 0; j < taps; ++j)
            {
                const double c = coefficients[j];
                s0 += c * w[j];
                s1 += c * w[j + 1];
                s2 += c * w[j + 2];
                s3 += c * w[j + 3];
            }
            out[n * outStride] = s0;
            out[(n + 1) * outStride] = s1;
            out[(n + 2) * outStride] = s2;
            out[(n + 3) * outStride] = s3;
        }
        for (; i < count; ++i)
        {
            const auto n = static_cast<std::size_t> (i);
            double sum = startScale * start[n * startStride];
            const double* w = x + n;
            for (std::size_t j = 0; j < taps; ++j)
                sum += coefficients[j] * w[j];
            out[n * outStride] = sum;
        }
    }

    constexpr double zero = 0.0;
}

void Oversampler::Stage::up (int channel, const double* in, double* out, int count) noexcept
{
    auto& line = upLine[static_cast<std::size_t> (channel)];
    const double* x = line.append (in, count, 1, 0); // output i's window starts at x[i]

    // The even outputs: a convolution (0 + taps, as the sums always started).
    convolve (upTaps.data(), upTaps.size(), x, &zero, 0, 0.0, out, 2, count);

    // The odd ones: x[m - K + 1], the centre tap, times the gain of two.
    for (int i = 0; i < count; ++i)
        out[2 * i + 1] = x[static_cast<std::size_t> (i) + halfLength];

    line.shift (count);
}

void Oversampler::Stage::down (int channel, const double* in, double* out, int count) noexcept
{
    auto& even = downEven[static_cast<std::size_t> (channel)];
    auto& odd = downOdd[static_cast<std::size_t> (channel)];
    const double* x = even.append (in, count, 2, 0);
    const double* o = odd.append (in, count, 2, 1); // o[i] = w[2m - 2K + 1] for output i

    convolve (downTaps.data(), downTaps.size(), x, o, 1, 0.5, out, 1, count);

    even.shift (count);
    odd.shift (count);
}

//==============================================================================
void Oversampler::prepare (int numChannels, int maxBlockSize, int maxFactor)
{
    channelCount = std::max (numChannels, 1);
    maxBlock = std::max (maxBlockSize, 1);
    maxStagesPrepared = std::clamp (static_cast<int> (std::bit_width (static_cast<unsigned> (std::max (maxFactor, 1)))) - 1, 0, maxStages);

    for (int s = 0; s < maxStagesPrepared; ++s)
    {
        auto& stage = stageFilters[static_cast<std::size_t> (s)];
        stage.design (stageHalfLengths[static_cast<std::size_t> (s)], stageAttenuationDb);
        stage.prepare (channelCount, maxBlock << s);
    }

    const auto channels = static_cast<std::size_t> (channelCount);
    const auto topSize = static_cast<std::size_t> (maxBlock) << maxStagesPrepared;
    scratchA.assign (channels, std::vector<double> (topSize, 0.0));
    scratchB.assign (channels, std::vector<double> (topSize, 0.0));
    topRate.assign (channels, std::vector<float> (topSize, 0.0f));
    topRatePointers.assign (channels, nullptr);
    for (std::size_t ch = 0; ch < channels; ++ch)
        topRatePointers[ch] = topRate[ch].data();
    pad.assign (channels, std::vector<float> (static_cast<std::size_t> (1) << maxStagesPrepared, 0.0f));

    setFactor (1 << maxStagesPrepared);
}

int Oversampler::latencyForFactor (int factor) const noexcept
{
    const int s = std::clamp (static_cast<int> (std::bit_width (static_cast<unsigned> (std::max (factor, 1)))) - 1, 0, maxStages);

    // Total delay in top-rate samples, then rounded up to a whole base-rate sample.
    int topDelay = 0;
    for (int i = 0; i < s; ++i)
    {
        const auto k = static_cast<int> (stageHalfLengths[static_cast<std::size_t> (i)]);
        topDelay += (4 * k - 2) << (s - 1 - i);
    }
    const int top = 1 << s;
    return (topDelay + top - 1) / top;
}

void Oversampler::setFactor (int factor) noexcept
{
    stages = std::clamp (static_cast<int> (std::bit_width (static_cast<unsigned> (std::max (factor, 1)))) - 1, 0, maxStagesPrepared);

    int topDelay = 0;
    for (int i = 0; i < stages; ++i)
        topDelay += stageFilters[static_cast<std::size_t> (i)].topRateDelay() << (stages - 1 - i);

    const int top = 1 << stages;
    latency = (topDelay + top - 1) / top;
    padSamples = latency * top - topDelay;

    reset();
}

void Oversampler::reset() noexcept
{
    for (int s = 0; s < maxStagesPrepared; ++s)
        stageFilters[static_cast<std::size_t> (s)].clear();
    for (auto& line : pad)
        std::fill (line.begin(), line.end(), 0.0f);
    padWrite = 0;
}

float* const* Oversampler::upsample (const float* const* input, int numChannels, int numSamples) noexcept
{
    const int used = std::min (numChannels, channelCount);
    const int topCount = numSamples << stages;

    for (int ch = 0; ch < used; ++ch)
    {
        const auto c = static_cast<std::size_t> (ch);
        auto* top = topRate[c].data();

        if (stages == 0)
        {
            std::copy (input[ch], input[ch] + numSamples, top);
            continue;
        }

        double* a = scratchA[c].data();
        double* b = scratchB[c].data();
        for (int i = 0; i < numSamples; ++i)
            a[i] = input[ch][i];

        int count = numSamples;
        for (int s = 0; s < stages; ++s)
        {
            stageFilters[static_cast<std::size_t> (s)].up (ch, a, b, count);
            std::swap (a, b);
            count *= 2;
        }

        // Pad delay at the top rate so the round trip is a whole number of base samples.
        if (padSamples > 0)
        {
            auto& line = pad[c];
            int write = padWrite;
            for (int i = 0; i < topCount; ++i)
            {
                const float delayed = line[static_cast<std::size_t> (write)];
                line[static_cast<std::size_t> (write)] = static_cast<float> (a[i]);
                top[i] = delayed;
                write = (write + 1) % padSamples;
            }
        }
        else
        {
            for (int i = 0; i < topCount; ++i)
                top[i] = static_cast<float> (a[i]);
        }
    }

    if (padSamples > 0)
        padWrite = (padWrite + topCount) % padSamples;

    return topRatePointers.data();
}

void Oversampler::downsample (float* const* output, int numChannels, int numSamples) noexcept
{
    const int used = std::min (numChannels, channelCount);

    for (int ch = 0; ch < used; ++ch)
    {
        const auto c = static_cast<std::size_t> (ch);
        const auto* top = topRate[c].data();

        if (stages == 0)
        {
            std::copy (top, top + numSamples, output[ch]);
            continue;
        }

        double* a = scratchA[c].data();
        double* b = scratchB[c].data();
        int count = numSamples << stages;
        for (int i = 0; i < count; ++i)
            a[i] = top[i];

        for (int s = stages - 1; s >= 0; --s)
        {
            count /= 2;
            stageFilters[static_cast<std::size_t> (s)].down (ch, a, b, count);
            std::swap (a, b);
        }

        for (int i = 0; i < numSamples; ++i)
            output[ch][i] = static_cast<float> (a[i]);
    }
}

} // namespace keel
