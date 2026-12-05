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
void Oversampler::History::prepare (std::size_t newLength)
{
    length = std::max<std::size_t> (newLength, 1);
    data.assign (2 * length, 0.0);
    position = 0;
}

void Oversampler::History::clear() noexcept
{
    std::fill (data.begin(), data.end(), 0.0);
    position = 0;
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
        // History windows run oldest to newest; side[i] multiplies x[m - i].
        upTaps[j] = 2.0 * side[side.size() - 1 - j];
        downTaps[j] = side[side.size() - 1 - j];
    }
}

void Oversampler::Stage::prepare (int numChannels)
{
    const auto channels = static_cast<std::size_t> (numChannels);
    upHistory.assign (channels, {});
    downEven.assign (channels, {});
    downOdd.assign (channels, {});
    for (std::size_t ch = 0; ch < channels; ++ch)
    {
        upHistory[ch].prepare (2 * halfLength);
        downEven[ch].prepare (2 * halfLength);
        downOdd[ch].prepare (halfLength + 1);
    }
}

void Oversampler::Stage::clear() noexcept
{
    for (auto& h : upHistory)
        h.clear();
    for (auto& h : downEven)
        h.clear();
    for (auto& h : downOdd)
        h.clear();
}

void Oversampler::Stage::up (int channel, const double* in, double* out, int count) noexcept
{
    auto& history = upHistory[static_cast<std::size_t> (channel)];
    const std::size_t taps = upTaps.size(); // 2K
    const double* coefficients = upTaps.data();

    for (int i = 0; i < count; ++i)
    {
        history.push (in[i]);
        const double* x = history.window();

        double sum = 0.0;
        for (std::size_t j = 0; j < taps; ++j)
            sum += coefficients[j] * x[j];

        out[2 * i] = sum;
        out[2 * i + 1] = x[halfLength]; // x[m - K + 1]: the centre tap, times the gain of two
    }
}

void Oversampler::Stage::down (int channel, const double* in, double* out, int count) noexcept
{
    auto& even = downEven[static_cast<std::size_t> (channel)];
    auto& odd = downOdd[static_cast<std::size_t> (channel)];
    const std::size_t taps = downTaps.size();
    const double* coefficients = downTaps.data();

    for (int i = 0; i < count; ++i)
    {
        even.push (in[2 * i]);
        odd.push (in[2 * i + 1]);
        const double* x = even.window();

        double sum = 0.5 * odd.window()[0]; // w[2m - 2K + 1]
        for (std::size_t j = 0; j < taps; ++j)
            sum += coefficients[j] * x[j];

        out[i] = sum;
    }
}

//==============================================================================
void Oversampler::prepare (int numChannels, int maxBlockSize, int maxFactor)
{
    channelCount = std::max (numChannels, 1);
    maxBlock = std::max (maxBlockSize, 1);
    maxStagesPrepared = std::clamp (std::bit_width (static_cast<unsigned> (std::max (maxFactor, 1))) - 1, 0, maxStages);

    for (int s = 0; s < maxStagesPrepared; ++s)
    {
        auto& stage = stageFilters[static_cast<std::size_t> (s)];
        stage.design (stageHalfLengths[static_cast<std::size_t> (s)], stageAttenuationDb);
        stage.prepare (channelCount);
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
    const int s = std::clamp (std::bit_width (static_cast<unsigned> (std::max (factor, 1))) - 1, 0, maxStages);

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
    stages = std::clamp (std::bit_width (static_cast<unsigned> (std::max (factor, 1))) - 1, 0, maxStagesPrepared);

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
