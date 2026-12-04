// Fine peaks: the fast stage reading the crest between its samples (see PeakLimiter).

#include "AllocationCounter.h"
#include "LimiterChain.h"
#include "PeakLimiter.h"
#include "QualityMeasures.h"
#include "TestSignals.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <numbers>
#include <random>

namespace
{
    keel::LimiterChain::Settings shipped (bool finePeaks)
    {
        // As Keel ships: Clear style, 4x oversampling, true peak 8x, ceiling -1 dB.
        keel::LimiterChain::Settings s;
        s.ceiling = std::pow (10.0, -1.0 / 20.0);
        s.oversampling = 4;
        s.truePeak = true;
        s.truePeakFactor = 8;
        s.attackSeconds = 0.0015;
        s.releaseSeconds = 0.05;
        s.releaseAdaptivity = 0.5;
        s.lowEndHold = 1.0;
        s.finePeaks = finePeaks;
        return s;
    }

    keel::test::Buffer processAligned (const keel::LimiterChain::Settings& s, keel::test::Buffer buffer, double sampleRate)
    {
        keel::LimiterChain chain;
        chain.prepare (sampleRate, static_cast<int> (buffer.size()), 512, 0.005, 0.1);
        chain.setSettings (s);
        const int latency = chain.getLatencySamples();
        keel::test::appendSilence (buffer, latency);
        std::mt19937 random (11);
        keel::test::runInBlocks (chain, buffer, random, 512);
        for (auto& channel : buffer)
        {
            channel.erase (channel.begin(), channel.begin() + latency);
            channel.resize (channel.size() - 4096); // the filters seeing the end
        }
        return buffer;
    }
}

TEST_CASE ("finePeak reads a sinusoid's crest whatever the sample phase", "[engine]")
{
    std::mt19937 random (7);
    std::uniform_real_distribution<double> unit (0.0, 1.0);
    for (int i = 0; i < 100000; ++i)
    {
        const double w = 0.001 + 1.4 * unit (random); // up to about 0.45 pi per sample
        const double d = unit (random) - 0.5;          // crest offset from the middle sample
        const double amplitude = 0.01 + unit (random);
        const double sign = unit (random) < 0.5 ? -1.0 : 1.0;
        auto at = [&] (int k) { return static_cast<float> (sign * amplitude * std::cos (w * (k - d))); };

        const float a = at (-1), b = at (0), c = at (1);
        if (std::abs (a) > std::abs (b) || std::abs (c) > std::abs (b))
            continue; // the crest is nearer another sample: that one is the maximum
        CAPTURE (w, d, amplitude);
        const float peak = keel::PeakLimiter::finePeak (a, b, c, std::cos (0.75));
        CHECK (peak >= std::abs (b));
        CHECK (std::abs (peak - amplitude) <= 2.0e-4 * amplitude + 1.0e-6);
    }
}

TEST_CASE ("finePeak stays between the sample and the band-limit bound", "[engine]")
{
    std::mt19937 random (8);
    std::uniform_real_distribution<float> noise (-1.0f, 1.0f);
    const double cosHalfMaxStep = std::cos (std::numbers::pi / 8.0);
    for (int i = 0; i < 100000; ++i)
    {
        const float a = noise (random), b = noise (random), c = noise (random);
        const float peak = keel::PeakLimiter::finePeak (a, b, c, cosHalfMaxStep);
        CHECK (peak >= std::abs (b));
        CHECK (peak <= std::abs (b) / static_cast<float> (cosHalfMaxStep) * (1.0f + 1.0e-6f));
    }
    // Not a local maximum: just the sample.
    CHECK (keel::PeakLimiter::finePeak (0.5f, 0.4f, 0.1f, cosHalfMaxStep) == 0.4f);
    CHECK (keel::PeakLimiter::finePeak (-0.1f, 0.4f, -0.45f, cosHalfMaxStep) == 0.4f);
    CHECK (keel::PeakLimiter::finePeak (0.0f, 0.0f, 0.0f, cosHalfMaxStep) == 0.0f);
}

TEST_CASE ("PeakLimiter with fine peaks never lets a sample past the ceiling", "[engine]")
{
    const double sampleRate = GENERATE (44100.0, 192000.0);
    const double maxStep = GENERATE (std::numbers::pi, std::numbers::pi / 4.0);
    std::mt19937 random (42);
    keel::PeakLimiter limiter;
    limiter.prepare (sampleRate, 2, 0.002, 0.05, maxStep);
    keel::PeakLimiter::Settings s;
    s.ceiling = 0.891;
    s.attackSeconds = 0.0015;
    s.releaseSeconds = 0.05;
    s.stereoLink = 0.5; // the per-channel chains use the fine levels too
    s.finePeaks = true;
    limiter.setSettings (s);

    auto buffer = keel::test::makeTorture (2, static_cast<int> (sampleRate * 0.5), sampleRate, random);
    keel::test::appendSilence (buffer, 2000);
    keel::test::runInBlocks (limiter, buffer, random, 700);

    CHECK (limiter.getSafetyCatches() == 0);
    CHECK (keel::test::samplePeak (buffer) <= 0.891f);
}

TEST_CASE ("Fine peaks change nothing while every crest is under the ceiling", "[engine]")
{
    std::mt19937 random (5);
    const double sampleRate = 48000.0;
    // Band-limited to 18 kHz at peak 0.5: at 4x the crests are at most a hair above 0.5.
    const auto input = keel::test::makeBandLimited (2, 48000, sampleRate, 18000.0, 0.5, random);
    auto off = shipped (false), on = shipped (true);
    off.ceiling = on.ceiling = 0.6;
    const auto a = processAligned (off, input, sampleRate);
    const auto b = processAligned (on, input, sampleRate);
    for (std::size_t ch = 0; ch < a.size(); ++ch)
        CHECK (a[ch] == b[ch]);
}

TEST_CASE ("Fine peaks steady the gain on a high twin tone", "[engine]")
{
    // 19 + 20 kHz at 48 kHz, 6 dB over: the sampled crest drifts against the grid
    // and the gain follows it; with fine peaks only the crest itself counts.
    const double sampleRate = 48000.0;
    const auto s = shipped (false);
    const double peak = s.ceiling * std::pow (10.0, 6.0 / 20.0);
    const int samples = keel::test::imdFftSize * 2 + 4096;
    const auto input = keel::test::makeTwoTone (2, samples, sampleRate, 19000.0, 0.5 * peak, 20000.0, 0.5 * peak);

    const double off = keel::test::twinToneImd (processAligned (shipped (false), input, sampleRate)[0], sampleRate, 19000.0, 20000.0).everything;
    const double on = keel::test::twinToneImd (processAligned (shipped (true), input, sampleRate)[0], sampleRate, 19000.0, 20000.0).everything;
    CAPTURE (off, on);
    CHECK (on < -68.0);
    CHECK (on < off - 18.0);
}

TEST_CASE ("Fine peaks don't allocate", "[engine]")
{
    keel::LimiterChain chain;
    chain.prepare (48000.0, 2, 512, 0.005, 0.1);
    std::mt19937 random (3);
    auto buffer = keel::test::makeTorture (2, 512, 48000.0, random);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };

    keel::test::AllocationCounter counter;
    for (bool fine : { true, false, true })
    {
        auto s = shipped (fine);
        s.stereoLink = 0.5;
        chain.setSettings (s);
        chain.process (pointers, 2, 512);
    }
    CHECK (counter.count() == 0);
}
