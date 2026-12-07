#pragma once

#include <array>
#include <cstddef>
#include <vector>

namespace keel
{

/** Linear-phase oversampling by 1, 2, 4, 8, 16 or 32 with a cascade of half-band FIRs.

    Each stage doubles the rate. A half-band filter has every other tap zero and a
    centre tap of one half, so one of each pair of upsampled outputs is a plain
    delayed copy of the input and only the other needs a convolution; downsampling
    the same way only computes the samples it keeps. The first stage carries the
    steep transition (passband to about 20 kHz at 44.1 kHz); later stages have room
    to spare and are short.

    Up then down is a pure delay for content in the passband. The stages' delays
    don't always add up to a whole number of base-rate samples, so a short pad at
    the top rate rounds the total up: getLatencySamples() is exact.

    Real-time safe: prepare() allocates; setFactor(), upsample() and downsample()
    don't.
*/
class Oversampler
{
public:
    static constexpr int maxStages = 5;

    void prepare (int numChannels, int maxBlockSize, int maxFactor);
    void reset() noexcept;

    /** A power of two from 1 to the maxFactor given to prepare(). Resets the filters. */
    void setFactor (int factor) noexcept;
    int getFactor() const noexcept { return 1 << stages; }

    /** Latency of upsample() followed by downsample(), in base-rate samples. */
    int getLatencySamples() const noexcept { return latency; }

    /** Upsamples numSamples (at most maxBlockSize) per channel. Returns one pointer
        per channel to numSamples * getFactor() samples, which may be processed in
        place before downsample(). */
    float* const* upsample (const float* const* input, int numChannels, int numSamples) noexcept;

    /** Downsamples the buffer upsample() returned into output (numSamples per channel). */
    void downsample (float* const* output, int numChannels, int numSamples) noexcept;

    /** Latency in base-rate samples a given factor would have. */
    int latencyForFactor (int factor) const noexcept;

private:
    /** Per channel: the last `keep` inputs (oldest first) followed by room for a
        block, so every output's window is one contiguous run. */
    struct Line
    {
        std::vector<double> data;
        std::size_t keep = 0;

        void prepare (std::size_t newKeep, std::size_t maxCount);
        void clear() noexcept;
        double* append (const double* in, int count, std::size_t stride, std::size_t offset) noexcept;
        void shift (int count) noexcept;
    };

    struct Stage
    {
        std::size_t halfLength = 1;          // K: the filter is 4K - 1 taps long
        std::vector<double> upTaps, downTaps; // non-zero side taps, oldest input first
        std::vector<Line> upLine, downEven, downOdd; // per channel

        void design (std::size_t k, double attenuationDb);
        void prepare (int numChannels, int maxInputCount);
        void clear() noexcept;
        int topRateDelay() const noexcept { return static_cast<int> (4 * halfLength - 2); } // up + down, in this stage's high-rate samples
        void up (int channel, const double* in, double* out, int count) noexcept;
        void down (int channel, const double* in, double* out, int count) noexcept;
    };

    std::array<Stage, maxStages> stageFilters;
    int channelCount = 0, maxBlock = 0, maxStagesPrepared = 0;
    int stages = 0, latency = 0, padSamples = 0;

    std::vector<std::vector<double>> scratchA, scratchB; // per channel, maxBlock * maxFactor
    std::vector<std::vector<float>> topRate;             // per channel
    std::vector<float*> topRatePointers;
    std::vector<std::vector<float>> pad; // per channel ring at the top rate
    int padWrite = 0;
};

} // namespace keel
