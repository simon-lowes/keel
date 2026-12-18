#include "AllocationCounter.h"
#include "LimiterChain.h"
#include "PeakLimiter.h"
#include "TestSignals.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace
{
    constexpr double twoPi = 2.0 * std::numbers::pi;

    /** Runs one PeakLimiter over a stereo signal sample by sample and returns
        each channel's gain (dB) at sample `at`. */
    struct GainTrace
    {
        std::vector<double> left, right;
    };

    GainTrace runAndTrace (keel::PeakLimiter& limiter, keel::test::Buffer buffer)
    {
        GainTrace trace;
        const std::size_t samples = buffer[0].size();
        trace.left.resize (samples);
        trace.right.resize (samples);
        for (std::size_t n = 0; n < samples; ++n)
        {
            float* pointers[] = { buffer[0].data() + n, buffer[1].data() + n };
            limiter.process (pointers, 2, 1);
            trace.left[n] = 20.0 * std::log10 (limiter.getChannelGain (0));
            trace.right[n] = 20.0 * std::log10 (limiter.getChannelGain (1));
        }
        return trace;
    }
}

TEST_CASE ("Steady link shares sustained reduction between channels", "[engine]")
{
    // Left sits 6 dB further over the ceiling than right, steadily.
    const double sampleRate = 48000.0;
    const int samples = static_cast<int> (sampleRate * 3);
    keel::test::Buffer buffer (2, std::vector<float> (static_cast<std::size_t> (samples)));
    for (int n = 0; n < samples; ++n)
    {
        buffer[0][static_cast<std::size_t> (n)] = static_cast<float> (2.0 * std::sin (twoPi * 300.0 * n / sampleRate));
        buffer[1][static_cast<std::size_t> (n)] = static_cast<float> (1.0 * std::sin (twoPi * 470.0 * n / sampleRate));
    }

    auto gapAtEnd = [&] (double steadyLink)
    {
        keel::PeakLimiter limiter;
        limiter.prepare (sampleRate, 2, 0.005, 0.1);
        keel::PeakLimiter::Settings s;
        s.ceiling = 0.5;
        s.stereoLink = 0.0;
        s.lowBandLink = 0.0;
        s.steadyLink = steadyLink;
        limiter.setSettings (s);
        const auto trace = runAndTrace (limiter, buffer);
        CHECK (limiter.getSafetyCatches() == 0);
        return std::abs (trace.left.back() - trace.right.back());
    };

    const double unlinked = gapAtEnd (0.0), half = gapAtEnd (0.5), full = gapAtEnd (1.0);
    CAPTURE (unlinked, half, full);
    CHECK (unlinked > 5.5);           // each channel limits on its own: 6 dB apart
    CHECK (half < 0.55 * unlinked);   // halfway shares about half of it
    CHECK (half > 0.45 * unlinked);
    CHECK (full < 0.05);              // fully shared: the same sustained gain
}

TEST_CASE ("Steady link leaves a short peak in one channel to that channel", "[engine]")
{
    // A quiet steady tone in both channels and one 3 ms burst far over the
    // ceiling in the left channel only.
    const double sampleRate = 48000.0;
    const int samples = static_cast<int> (sampleRate * 1.5);
    const int burst = static_cast<int> (sampleRate * 1.0);
    keel::test::Buffer buffer (2, std::vector<float> (static_cast<std::size_t> (samples)));
    for (int n = 0; n < samples; ++n)
    {
        const double tone = 0.3 * std::sin (twoPi * 200.0 * n / sampleRate);
        const double extra = n >= burst && n < burst + 144 ? 1.7 * std::sin (twoPi * 2000.0 * n / sampleRate) : 0.0;
        buffer[0][static_cast<std::size_t> (n)] = static_cast<float> (tone + extra);
        buffer[1][static_cast<std::size_t> (n)] = static_cast<float> (tone);
    }

    auto rightDip = [&] (double stereoLink, double steadyLink)
    {
        keel::PeakLimiter limiter;
        limiter.prepare (sampleRate, 2, 0.005, 0.1);
        keel::PeakLimiter::Settings s;
        s.ceiling = 0.5;
        s.stereoLink = stereoLink;
        s.lowBandLink = 0.0;
        s.steadyLink = steadyLink;
        limiter.setSettings (s);
        const auto trace = runAndTrace (limiter, buffer);
        CHECK (limiter.getSafetyCatches() == 0);
        return *std::min_element (trace.right.begin() + burst - 1000, trace.right.end());
    };

    const double linked = rightDip (1.0, 0.0), own = rightDip (0.0, 0.0), steady = rightDip (0.0, 1.0);
    CAPTURE (linked, own, steady);
    CHECK (linked < -8.0);           // fully linked: the right channel ducks with the left's burst
    CHECK (own > -0.01);             // unlinked: it doesn't
    CHECK (steady > 0.25 * linked);  // steady link: a 3 ms burst barely reaches the slow average
}

TEST_CASE ("At stereo link 100 % steady link changes nothing", "[engine]")
{
    const int oversampling = GENERATE (1, 4);
    CAPTURE (oversampling);
    std::mt19937 random (static_cast<unsigned> (5 + oversampling));
    const auto input = keel::test::makeTorture (2, 60000, 44100.0, random);

    auto run = [&] (double steadyLink)
    {
        keel::LimiterChain chain;
        chain.prepare (44100.0, 2, 512, 0.005, 0.1);
        keel::LimiterChain::Settings s;
        s.ceiling = 0.89;
        s.oversampling = oversampling;
        s.truePeak = true;
        s.steadyLink = steadyLink;
        chain.setSettings (s);
        auto buffer = input;
        std::mt19937 blocks (9);
        keel::test::runInBlocks (chain, buffer, blocks, 512);
        return buffer;
    };
    CHECK (run (0.0) == run (1.0));
}

TEST_CASE ("Steady link keeps the ceiling whatever it and the stereo link do", "[engine]")
{
    const int oversampling = GENERATE (1, 4, 32);
    const int truePeak = GENERATE (0, 8);
    const int channels = GENERATE (2, 3);
    CAPTURE (oversampling, truePeak, channels);

    const double sampleRate = 44100.0;
    const double ceiling = 0.89;
    keel::LimiterChain chain;
    chain.prepare (sampleRate, channels, 512, 0.005, 0.1);
    keel::LimiterChain::Settings s;
    s.ceiling = ceiling;
    s.oversampling = oversampling;
    s.truePeak = truePeak > 0;
    s.truePeakFactor = std::max (truePeak, 4);
    s.lowEndHold = 1.0;
    s.releaseAdaptivity = 1.0;
    s.ride = 0.3;
    s.finePeaks = oversampling == 4;

    std::mt19937 random (static_cast<unsigned> (oversampling * 13 + truePeak + channels));
    auto buffer = keel::test::makeTorture (channels, 100000, sampleRate, random);
    // Different levels per channel, changing, so the sustained gains differ.
    std::uniform_real_distribution<float> scale (0.05f, 1.0f);
    for (std::size_t ch = 1; ch < buffer.size(); ++ch)
        for (std::size_t n = 0; n < buffer[ch].size(); n += 5000)
        {
            const float k = scale (random);
            for (std::size_t m = n; m < std::min (n + 5000, buffer[ch].size()); ++m)
                buffer[ch][m] *= k;
        }
    keel::test::appendSilence (buffer, 4000);

    std::uniform_real_distribution<double> unit (0.0, 1.0);
    std::uniform_int_distribution<int> blockSizes (1, 1024);
    const int total = static_cast<int> (buffer[0].size());
    for (int start = 0; start < total;)
    {
        // Snap to the ends often, so switching on, off, linked and unlinked are all exercised.
        const double r = unit (random), q = unit (random);
        s.stereoLink = r < 0.2 ? 1.0 : (r < 0.5 ? 0.0 : unit (random));
        s.steadyLink = q < 0.2 ? 0.0 : (q < 0.5 ? 1.0 : unit (random));
        s.lowBandLink = unit (random);
        chain.setSettings (s);

        const int block = std::min (blockSizes (random), total - start);
        std::vector<float*> pointers;
        for (auto& channel : buffer)
            pointers.push_back (channel.data() + start);
        chain.process (pointers.data(), channels, block);
        start += block;
    }

    CHECK (keel::test::samplePeak (buffer) <= static_cast<float> (ceiling));
    CHECK (chain.getSafetyCatches() == 0);
}

TEST_CASE ("Steady link doesn't allocate while processing", "[engine]")
{
    keel::LimiterChain chain;
    chain.prepare (48000.0, 2, 512, 0.005, 0.1);
    keel::LimiterChain::Settings s;
    s.ceiling = 0.8;
    s.oversampling = 4;
    s.truePeak = true;

    std::mt19937 random (4);
    auto buffer = keel::test::makeTorture (2, 512, 48000.0, random);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };

    keel::test::AllocationCounter counter;
    for (int i = 0; i < 40; ++i)
    {
        s.stereoLink = (i % 3 == 0) ? 1.0 : 0.1 * (i % 10);
        s.steadyLink = (i % 4 == 0) ? 0.0 : 0.25 * (i % 4);
        chain.setSettings (s);
        chain.process (pointers, 2, 512);
    }
    CHECK (counter.count() == 0);
}
