#include "AllocationCounter.h"
#include "PeakLimiter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <random>
#include <vector>

namespace
{
    using Buffer = std::vector<std::vector<float>>;

    Buffer makeBuffer (int channels, int samples) { return Buffer (static_cast<std::size_t> (channels), std::vector<float> (static_cast<std::size_t> (samples), 0.0f)); }

    /** Runs the limiter over the whole buffer in blocks of varying size. */
    void run (keel::PeakLimiter& limiter, Buffer& buffer, std::mt19937& random)
    {
        std::uniform_int_distribution<int> blockSizes (1, 1024);
        const int total = static_cast<int> (buffer[0].size());
        std::vector<float*> pointers (buffer.size());

        for (int start = 0; start < total;)
        {
            const int block = std::min (blockSizes (random), total - start);
            for (std::size_t ch = 0; ch < buffer.size(); ++ch)
                pointers[ch] = buffer[ch].data() + start;
            limiter.process (pointers.data(), static_cast<int> (buffer.size()), block);
            start += block;
        }
    }

    float peakOf (const Buffer& buffer)
    {
        float peak = 0.0f;
        for (const auto& channel : buffer)
            for (float s : channel)
                peak = std::max (peak, std::abs (s));
        return peak;
    }

    /** Hard material for a limiter: noise, impulses, square bursts, near-Nyquist sines. */
    Buffer makeTorture (int channels, int samples, double sampleRate, std::mt19937& random)
    {
        auto buffer = makeBuffer (channels, samples);
        std::uniform_real_distribution<float> noise (-1.0f, 1.0f);
        std::uniform_real_distribution<float> level (0.0f, 30.0f); // up to +30 dB over a 1.0 ceiling
        std::uniform_int_distribution<int> kind (0, 4);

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
                        default: s = static_cast<float> (std::sin (2.0 * std::numbers::pi * freq * n / sampleRate + ch)); break;
                    }
                    buffer[static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)] = s * gain;
                }
            }
        }
        return buffer;
    }
}

TEST_CASE ("PeakLimiter never lets a sample past the ceiling", "[engine]")
{
    const double sampleRate = GENERATE (44100.0, 96000.0);
    const double lookahead = GENERATE (0.0005, 0.002, 0.005);
    const double attackFraction = GENERATE (0.1, 1.0);
    const double hold = GENERATE (0.0, 0.01);
    const double release = GENERATE (0.005, 0.2);

    std::mt19937 random (42);
    keel::PeakLimiter limiter;
    limiter.prepare (sampleRate, 2, lookahead, 0.05);
    limiter.setSettings ({ 0.891, lookahead * attackFraction, hold, release }); // ceiling -1 dB

    auto buffer = makeTorture (2, static_cast<int> (sampleRate * 0.5), sampleRate, random);
    run (limiter, buffer, random);

    CHECK (limiter.getSafetyCatches() == 0);
    CHECK (peakOf (buffer) <= 0.891f);
}

TEST_CASE ("PeakLimiter holds the ceiling while settings change mid-stream", "[engine]")
{
    std::mt19937 random (7);
    std::uniform_real_distribution<double> unit (0.0, 1.0);
    const double sampleRate = 48000.0, lookahead = 0.003;

    keel::PeakLimiter limiter;
    limiter.prepare (sampleRate, 2, lookahead, 0.05);

    auto buffer = makeTorture (2, static_cast<int> (sampleRate * 2), sampleRate, random);
    std::vector<float*> pointers (2);

    for (std::size_t start = 0; start < buffer[0].size(); start += 256)
    {
        limiter.setSettings ({ 0.8, lookahead * unit (random), 0.05 * unit (random), 0.001 + 0.5 * unit (random) });
        const int block = static_cast<int> (std::min<std::size_t> (256, buffer[0].size() - start));
        pointers[0] = buffer[0].data() + start;
        pointers[1] = buffer[1].data() + start;
        limiter.process (pointers.data(), 2, block);

        for (int ch = 0; ch < 2; ++ch)
            for (int n = 0; n < block; ++n)
                REQUIRE (std::abs (pointers[static_cast<std::size_t> (ch)][n]) <= 0.8f);
    }

    CHECK (limiter.getSafetyCatches() == 0);
}

TEST_CASE ("PeakLimiter is a pure delay below the ceiling", "[engine]")
{
    const double sampleRate = 48000.0;
    keel::PeakLimiter limiter;
    limiter.prepare (sampleRate, 2, 0.002, 0.0);
    limiter.setSettings ({ 1.0, 0.002, 0.0, 0.05 });

    const int latency = limiter.getLatencySamples();
    REQUIRE (latency == 96);

    std::mt19937 random (3);
    std::uniform_real_distribution<float> noise (-0.5f, 0.5f);
    auto input = makeBuffer (2, 20000);
    for (auto& ch : input)
        for (auto& s : ch)
            s = noise (random);

    auto output = input;
    run (limiter, output, random);

    // Exactly the input, delayed by the reported latency: the null is perfect.
    for (std::size_t ch = 0; ch < 2; ++ch)
        for (std::size_t n = static_cast<std::size_t> (latency); n < input[ch].size(); ++n)
            REQUIRE (output[ch][n] == input[ch][n - static_cast<std::size_t> (latency)]);
}

TEST_CASE ("PeakLimiter brings a loud sine to the ceiling, not below", "[engine]")
{
    const double sampleRate = 48000.0;
    keel::PeakLimiter limiter;
    limiter.prepare (sampleRate, 1, 0.002, 0.0);
    limiter.setSettings ({ 0.5, 0.002, 0.0, 0.05 });

    auto buffer = makeBuffer (1, 48000);
    for (std::size_t n = 0; n < buffer[0].size(); ++n)
        buffer[0][n] = static_cast<float> (2.0 * std::sin (2.0 * std::numbers::pi * 1000.0 * static_cast<double> (n) / sampleRate));

    std::mt19937 random (1);
    run (limiter, buffer, random);

    // Last quarter second, once settled: peaks sit just under the ceiling.
    float peak = 0.0f;
    for (std::size_t n = 36000; n < buffer[0].size(); ++n)
        peak = std::max (peak, std::abs (buffer[0][n]));

    CHECK (peak <= 0.5f);
    CHECK (peak > 0.5f * 0.95f); // within about 0.45 dB
}

TEST_CASE ("PeakLimiter doesn't allocate while processing", "[engine]")
{
    keel::PeakLimiter limiter;
    limiter.prepare (48000.0, 2, 0.003, 0.05);

    std::mt19937 random (9);
    auto buffer = makeTorture (2, 4096, 48000.0, random);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };

    keel::test::AllocationCounter counter;
    limiter.setSettings ({ 0.9, 0.002, 0.01, 0.1 });
    limiter.process (pointers, 2, 4096);
    CHECK (counter.count() == 0);
}

TEST_CASE ("PeakLimiter holds the ceiling over a long random run", "[.stress][stress]")
{
    std::mt19937 random (2026);
    std::uniform_real_distribution<double> unit (0.0, 1.0);

    for (int run_ = 0; run_ < 40; ++run_)
    {
        const double sampleRate = unit (random) < 0.5 ? 44100.0 : 192000.0;
        const double lookahead = 0.0002 + 0.01 * unit (random);
        keel::PeakLimiter limiter;
        limiter.prepare (sampleRate, 2, lookahead, 0.05);
        limiter.setSettings ({ 0.1 + 0.9 * unit (random), lookahead * unit (random), 0.05 * unit (random), 0.0005 + unit (random) });

        auto buffer = makeTorture (2, static_cast<int> (sampleRate), sampleRate, random);
        run (limiter, buffer, random);

        // The clamp may catch one-ulp rounding, never more.
        REQUIRE (limiter.getSafetyCatches() == 0);
    }
}

TEST_CASE ("PeakLimiter sanitizes NaN and Inf inputs without bypassing ceiling or poisoning bass state", "[engine][regression]")
{
    const double sampleRate = 48000.0;
    const float ceiling = 0.5f;

    keel::PeakLimiter limiter;
    limiter.prepare (sampleRate, 2, 0.002, 0.05);
    keel::PeakLimiter::Settings s;
    s.ceiling = ceiling;
    s.attackSeconds = 0.0; // boxLength == 1, previously let (+Inf) * 0.0f produce NaN
    s.releaseSeconds = 0.05;
    s.lowEndHold = 0.8;
    s.finePeaks = true;
    limiter.setSettings (s);

    auto buffer = makeBuffer (2, 4096);
    for (std::size_t n = 0; n < buffer[0].size(); ++n)
    {
        const float tone = static_cast<float> (0.8 * std::sin (2.0 * std::numbers::pi * 100.0 * static_cast<double> (n) / sampleRate));
        buffer[0][n] = tone;
        buffer[1][n] = -tone;
    }

    buffer[0][10] = std::numeric_limits<float>::infinity();
    buffer[1][10] = -std::numeric_limits<float>::infinity();
    buffer[0][11] = std::numeric_limits<float>::quiet_NaN();
    buffer[1][12] = std::numeric_limits<float>::quiet_NaN();
    buffer[0][200] = std::numeric_limits<float>::infinity();

    float* pointers[] = { buffer[0].data(), buffer[1].data() };
    limiter.process (pointers, 2, static_cast<int> (buffer[0].size()));

    CHECK (limiter.getSafetyCatches() == 0);
    for (std::size_t ch = 0; ch < 2; ++ch)
        for (float sample : buffer[ch])
        {
            REQUIRE (std::isfinite (sample));
            REQUIRE (std::abs (sample) <= ceiling);
        }

    // Subsequent finite audio must still come out non-zero (no permanent NaN latch).
    float tailPeak = 0.0f;
    for (std::size_t n = 3000; n < buffer[0].size(); ++n)
        tailPeak = std::max (tailPeak, std::abs (buffer[0][n]));
    CHECK (tailPeak > 0.4f);
}

TEST_CASE ("PeakLimiter validates invalid sample rates and NaN ceiling", "[engine][regression]")
{
    keel::PeakLimiter limiter;
    limiter.prepare (0.0, 2, 0.002, 0.05);
    keel::PeakLimiter::Settings s;
    s.ceiling = std::numeric_limits<double>::quiet_NaN();
    limiter.setSettings (s);
    CHECK (std::isfinite (limiter.getCeiling()));
    CHECK (limiter.getCeiling() > 0.0f);

    auto buffer = makeBuffer (2, 256);
    for (auto& ch : buffer)
        std::fill (ch.begin(), ch.end(), 0.5f);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };
    limiter.process (pointers, 2, 256);
    for (const auto& ch : buffer)
        for (float sample : ch)
            REQUIRE (std::isfinite (sample));
}

TEST_CASE ("PeakLimiter Box::setLength is idempotent across repeated unchanged setSettings calls", "[engine][regression]")
{
    const double sampleRate = 48000.0;
    keel::PeakLimiter::Settings s;
    s.ceiling = 0.7;
    s.attackSeconds = 0.005;
    s.holdSeconds = 0.01;
    s.releaseSeconds = 0.05;

    keel::PeakLimiter once, repeated;
    once.prepare (sampleRate, 2, 0.005, 0.05);
    repeated.prepare (sampleRate, 2, 0.005, 0.05);
    once.setSettings (s);
    repeated.setSettings (s);

    std::mt19937 random (123);
    auto bufOnce = makeTorture (2, 4096, sampleRate, random);
    auto bufRepeated = bufOnce;

    float* pOnce[] = { bufOnce[0].data(), bufOnce[1].data() };
    once.process (pOnce, 2, 4096);

    keel::test::AllocationCounter counter;
    for (int start = 0; start < 4096; start += 32)
    {
        repeated.setSettings (s);
        float* pRep[] = { bufRepeated[0].data() + start, bufRepeated[1].data() + start };
        repeated.process (pRep, 2, 32);
    }

    // Repeated unchanged setSettings calls must not allocate or perturb box state.
    for (int i = 0; i < 10000; ++i)
        repeated.setSettings (s);

    CHECK (counter.count() == 0);
    CHECK (bufOnce == bufRepeated);
}
