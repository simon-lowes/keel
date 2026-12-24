#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace keel
{

/** Stereo sample-rate conversion between any two rates, with no delay to account for:
    output k is the input at time k * from / to exactly. It simply comes out once the input
    it needs has gone in (half the kernel, about 1.5 ms).

    Kaiser-windowed sinc: 100 dB down from the lower rate's Nyquist, flat to 0.45 of it.
    Equal rates pass straight through. For the codec preview's own thread: it allocates. */
class Resampler
{
public:
    using Stereo = std::array<std::vector<float>, 2>;

    Resampler (double fromRate, double toRate);

    /** Appends to `output` everything the input so far allows. */
    void process (const float* left, const float* right, std::size_t count, Stereo& output);

private:
    static constexpr int crossings = 64;      // either side of the centre
    static constexpr int stepsPerCrossing = 1024;

    std::int64_t from, to;
    double halfWidth = 0.0, stepsPerSample = 0.0;
    std::vector<float> kernel;                // one side, read with linear interpolation

    Stereo history;                           // input from historyStart on
    std::int64_t historyStart = 0, nextOutput = 0;
};

} // namespace keel
