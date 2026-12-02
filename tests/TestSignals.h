#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

namespace keel::test
{

using Buffer = std::vector<std::vector<float>>;

inline Buffer makeBuffer (int channels, int samples)
{
    return Buffer (static_cast<std::size_t> (channels), std::vector<float> (static_cast<std::size_t> (samples), 0.0f));
}

/** Runs anything with process (float* const*, int, int) over a buffer in blocks of random size. */
template <typename Processor>
void runInBlocks (Processor& processor, Buffer& buffer, std::mt19937& random, int maxBlock = 1024)
{
    std::uniform_int_distribution<int> blockSizes (1, maxBlock);
    const int total = static_cast<int> (buffer[0].size());
    std::vector<float*> pointers (buffer.size());

    for (int start = 0; start < total;)
    {
        const int block = std::min (blockSizes (random), total - start);
        for (std::size_t ch = 0; ch < buffer.size(); ++ch)
            pointers[ch] = buffer[ch].data() + start;
        processor.process (pointers.data(), static_cast<int> (buffer.size()), block);
        start += block;
    }
}

/** A sum of sines below maxFrequency (Hz), peaking near `peak`. */
inline Buffer makeBandLimited (int channels, int samples, double sampleRate, double maxFrequency, double peak, std::mt19937& random)
{
    auto buffer = makeBuffer (channels, samples);
    std::uniform_real_distribution<double> unit (0.0, 1.0);
    constexpr int partials = 12;

    for (int ch = 0; ch < channels; ++ch)
    {
        double freqs[partials], phases[partials];
        for (int p = 0; p < partials; ++p)
        {
            freqs[p] = 20.0 + (maxFrequency - 20.0) * unit (random);
            phases[p] = 2.0 * std::numbers::pi * unit (random);
        }
        for (int n = 0; n < samples; ++n)
        {
            double s = 0.0;
            for (int p = 0; p < partials; ++p)
                s += std::sin (2.0 * std::numbers::pi * freqs[p] * n / sampleRate + phases[p]);
            buffer[static_cast<std::size_t> (ch)][static_cast<std::size_t> (n)] = static_cast<float> (s * peak / partials);
        }
    }
    return buffer;
}

/** Hard material for a limiter: noise, impulses, square bursts, sines (some near
    Nyquist), at up to +30 dB over full scale. */
inline Buffer makeTorture (int channels, int samples, double sampleRate, std::mt19937& random)
{
    auto buffer = makeBuffer (channels, samples);
    std::uniform_real_distribution<float> noise (-1.0f, 1.0f);
    std::uniform_real_distribution<float> level (0.0f, 30.0f);
    std::uniform_int_distribution<int> kind (0, 5);

    int i = 0;
    while (i < samples)
    {
        const int length = std::min (samples - i, 200 + static_cast<int> (random() % 6000));
        const float gain = std::pow (10.0f, level (random) / 20.0f);
        const int k = kind (random);
        const double freq = (k == 3 ? 0.45 + 0.05 * noise (random) : 0.01 + 0.2 * std::abs (noise (random))) * sampleRate;

        for (int n = 0; n < length; ++n, ++i)
        {
            for (int ch = 0; ch < channels; ++ch)
            {
                float s = 0.0f;
                switch (k)
                {
                    case 0: s = noise (random); break;
                    case 1: s = (n % 997 == 0) ? (noise (random) > 0 ? 1.0f : -1.0f) : 0.0f; break;
                    case 2: s = ((n / 37) % 2 == 0) ? 1.0f : -1.0f; break;
                    case 5: s = (n % 2 == 0) ? 1.0f : -1.0f; break; // Nyquist itself
                    default: s = static_cast<float> (std::sin (2.0 * std::numbers::pi * freq * n / sampleRate + ch)); break;
                }
                buffer[static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)] = s * gain;
            }
        }
    }
    return buffer;
}

/** Appends silence, so a limiter's latency drains and a measurement of the
    output sees the signal end the way the limiter did (not cut off mid-burst). */
inline void appendSilence (Buffer& buffer, int samples)
{
    for (auto& channel : buffer)
        channel.resize (channel.size() + static_cast<std::size_t> (samples), 0.0f);
}

inline float samplePeak (const Buffer& buffer, std::size_t from = 0)
{
    float peak = 0.0f;
    for (const auto& channel : buffer)
        for (std::size_t n = from; n < channel.size(); ++n)
            peak = std::max (peak, std::abs (channel[n]));
    return peak;
}

} // namespace keel::test
