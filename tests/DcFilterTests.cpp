#include "AllocationCounter.h"
#include "DcFilter.h"
#include "LimiterChain.h"
#include "QualityMeasures.h"
#include "TestSignals.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <numbers>

namespace
{
    double dB (double linear) { return 20.0 * std::log10 (linear); }

    // Amplitude and phase (degrees) of a sine at `hz` in the last `count` samples,
    // by projection; exact when `count` holds whole cycles.
    std::pair<double, double> fit (const std::vector<float>& x, double sampleRate, double hz, std::size_t count)
    {
        double s = 0.0, c = 0.0;
        const std::size_t from = x.size() - count;
        for (std::size_t n = from; n < x.size(); ++n)
        {
            const double w = 2.0 * std::numbers::pi * hz * static_cast<double> (n) / sampleRate;
            s += x[n] * std::sin (w);
            c += x[n] * std::cos (w);
        }
        s *= 2.0 / static_cast<double> (count);
        c *= 2.0 / static_cast<double> (count);
        return { std::hypot (s, c), std::atan2 (c, s) * 180.0 / std::numbers::pi };
    }

    keel::test::Buffer constant (int channels, int samples, float value)
    {
        auto b = keel::test::makeBuffer (channels, samples);
        for (auto& ch : b)
            std::fill (ch.begin(), ch.end(), value);
        return b;
    }
}

TEST_CASE ("DcFilter's design removes DC and leaves the audio band alone", "[engine][dc]")
{
    const double sampleRate = GENERATE (44100.0, 48000.0, 96000.0, 192000.0);
    CAPTURE (sampleRate);
    keel::DcFilter filter;
    filter.prepare (sampleRate, 2);

    CHECK (filter.magnitudeAt (0.0) == 0.0);
    CHECK (std::abs (dB (filter.magnitudeAt (keel::DcFilter::cornerHz)) + 3.0103) < 0.001);
    CHECK (dB (filter.magnitudeAt (20.0)) > -0.02);
    CHECK (dB (filter.magnitudeAt (40.0)) > -0.002);
    CHECK (dB (filter.magnitudeAt (1000.0)) > -1.0e-6);
    CHECK (std::abs (filter.phaseDegreesAt (20.0)) < 21.0);
    CHECK (std::abs (filter.phaseDegreesAt (100.0)) < 4.1);
}

TEST_CASE ("DcFilter's measured response matches its design", "[engine][dc]")
{
    const double sampleRate = GENERATE (44100.0, 96000.0);
    const double hz = GENERATE (5.0, 10.0, 20.0, 40.0, 1000.0);
    CAPTURE (sampleRate, hz);

    keel::DcFilter filter;
    filter.prepare (sampleRate, 1);
    filter.setEnabled (true);

    const int total = static_cast<int> (sampleRate * 4);
    auto buffer = keel::test::makeBuffer (1, total);
    for (int n = 0; n < total; ++n)
        buffer[0][static_cast<std::size_t> (n)] = static_cast<float> (0.5 * std::sin (2.0 * std::numbers::pi * hz * n / sampleRate));
    const auto input = buffer;
    std::mt19937 random (5);
    keel::test::runInBlocks (filter, buffer, random, 512);

    const auto count = static_cast<std::size_t> (sampleRate); // one second: whole cycles at whole hertz
    const auto [inAmp, inPhase] = fit (input[0], sampleRate, hz, count);
    const auto [outAmp, outPhase] = fit (buffer[0], sampleRate, hz, count);
    CHECK (std::abs (dB (outAmp / inAmp) - dB (filter.magnitudeAt (hz))) < 0.001);
    double phase = outPhase - inPhase;
    if (phase > 180.0)
        phase -= 360.0;
    if (phase < -180.0)
        phase += 360.0;
    CHECK (std::abs (phase - filter.phaseDegreesAt (hz)) < 0.05);
}

TEST_CASE ("DcFilter removes an offset completely and settles within 0.35 s", "[engine][dc]")
{
    const double sampleRate = GENERATE (44100.0, 48000.0, 96000.0, 192000.0);
    CAPTURE (sampleRate);
    keel::DcFilter filter;
    filter.prepare (sampleRate, 2);
    filter.setEnabled (true);

    // Offset alone: how long until it stays 60 dB down.
    auto step = constant (2, static_cast<int> (sampleRate * 2), 0.5f);
    std::mt19937 random (9);
    keel::test::runInBlocks (filter, step, random, 512);
    std::size_t lastAbove = 0;
    for (std::size_t n = 0; n < step[0].size(); ++n)
        if (std::abs (step[0][n]) > 0.5e-3f)
            lastAbove = n;
    CAPTURE (static_cast<double> (lastAbove) / sampleRate);
    CHECK (static_cast<double> (lastAbove) / sampleRate < 0.35);
    CHECK (std::abs (step[0].back()) < 1.0e-7f);

    // An offset under music-like material: the mean of the output is gone.
    filter.reset();
    auto mixed = keel::test::makeBandLimited (2, static_cast<int> (sampleRate * 3), sampleRate, 16000.0, 0.5, random);
    for (auto& ch : mixed)
        for (auto& s : ch)
            s += 0.1f;
    keel::test::runInBlocks (filter, mixed, random, 512);
    double mean = 0.0;
    const auto from = mixed[0].size() - static_cast<std::size_t> (sampleRate);
    for (std::size_t n = from; n < mixed[0].size(); ++n)
        mean += mixed[0][n];
    mean /= sampleRate;
    CAPTURE (dB (std::abs (mean) + 1.0e-30));
    CHECK (std::abs (mean) < 1.0e-3); // the 0.1 offset is gone (what's left is the material's own low end)
}

TEST_CASE ("DcFilter off leaves the audio untouched", "[engine][dc]")
{
    keel::DcFilter filter;
    filter.prepare (48000.0, 2);
    std::mt19937 random (3);
    auto buffer = keel::test::makeBandLimited (2, 20000, 48000.0, 20000.0, 0.9, random);
    for (auto& ch : buffer)
        for (auto& s : ch)
            s += 0.2f;
    const auto input = buffer;
    keel::test::runInBlocks (filter, buffer, random, 512);
    CHECK (buffer == input);
    CHECK_FALSE (filter.isActive());
}

TEST_CASE ("DcFilter switches on and off without a step", "[engine][dc]")
{
    const double sampleRate = GENERATE (44100.0, 96000.0);
    CAPTURE (sampleRate);
    const float offset = 0.25f;
    keel::DcFilter filter;
    filter.prepare (sampleRate, 2);

    auto run = [&] (int samples)
    {
        auto b = constant (2, samples, offset);
        std::mt19937 random (11);
        keel::test::runInBlocks (filter, b, random, 300);
        return b;
    };
    auto largestStep = [] (const std::vector<float>& x, float previous)
    {
        float worst = std::abs (x[0] - previous);
        for (std::size_t n = 1; n < x.size(); ++n)
            worst = std::max (worst, std::abs (x[n] - x[n - 1]));
        return worst;
    };

    // On: the first sample is the input; the offset then decays smoothly.
    filter.setEnabled (true);
    auto on = run (static_cast<int> (sampleRate));
    CHECK (std::abs (on[0][0] - offset) < 1.0e-3f * offset);
    // The steepest the offset falls is its own decay (about 2 * 2 pi * 5 Hz / fs of it per sample).
    CHECK (largestStep (on[0], offset) < 2.0e-3f * offset);

    // Off: the removed offset fades back in over the fade time, then audio passes bit for bit.
    filter.setEnabled (false);
    const int fade = static_cast<int> (keel::DcFilter::fadeSeconds * sampleRate);
    auto off = run (fade + 100);
    const float allowed = offset / static_cast<float> (fade) * 1.01f + 1.0e-6f;
    CHECK (largestStep (off[0], on[0].back()) <= allowed);
    CHECK_FALSE (filter.isActive());
    auto after = run (1000);
    for (float s : after[0])
        REQUIRE (s == offset);

    // Back on mid-fade keeps running without a step either.
    filter.setEnabled (true);
    auto again = run (1000);
    filter.setEnabled (false);
    auto partial = run (fade / 2);
    filter.setEnabled (true);
    auto resumed = run (1000);
    CHECK (largestStep (partial[0], again[0].back()) <= allowed);
    // Ramping back up adds the fade's slope to the offset's own decay, still under 0.2 % of it per sample.
    CHECK (largestStep (resumed[0], partial[0].back()) <= allowed + 2.0e-3f * offset);
}

TEST_CASE ("DcFilter doesn't allocate", "[engine][dc]")
{
    keel::DcFilter filter;
    filter.prepare (48000.0, 2);
    auto buffer = constant (2, 512, 0.3f);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };
    keel::test::AllocationCounter counter;
    for (int i = 0; i < 50; ++i)
    {
        filter.setEnabled (i % 7 != 0);
        filter.process (pointers, 2, 512);
    }
    CHECK (counter.count() == 0);
}

TEST_CASE ("LimiterChain with the DC filter keeps its ceiling and latency, and gives back the offset's headroom", "[engine][dc]")
{
    const int oversampling = GENERATE (1, 4, 32);
    const int truePeak = GENERATE (0, 8);
    CAPTURE (oversampling, truePeak);
    const double sampleRate = 48000.0;

    auto settings = [&] (bool dc)
    {
        keel::LimiterChain::Settings s;
        s.ceiling = std::pow (10.0, -1.0 / 20.0);
        s.oversampling = oversampling;
        s.truePeak = truePeak > 0;
        s.truePeakFactor = truePeak > 0 ? truePeak : 8;
        s.dcFilter = dc;
        return s;
    };

    // A drum loop driven 8 dB over, sitting on a −20 dBFS offset.
    auto input = keel::test::makeDrumLoop (2, static_cast<int> (sampleRate * 6), sampleRate);
    const float peak = keel::test::samplePeak (input);
    const float drive = static_cast<float> (std::pow (10.0, 7.0 / 20.0)) / peak;
    for (auto& ch : input)
        for (auto& s : ch)
            s = s * drive + 0.1f;

    auto render = [&] (bool dc)
    {
        keel::LimiterChain chain;
        chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
        chain.setSettings (settings (dc));
        auto b = input;
        std::mt19937 random (21);
        keel::test::runInBlocks (chain, b, random, 512);
        CHECK (chain.getLatencySamples() == chain.latencyFor (settings (! dc)));
        return b;
    };

    const auto off = render (false);
    const auto on = render (true);
    CHECK (keel::test::samplePeak (on) <= static_cast<float> (settings (true).ceiling));
    CHECK (keel::test::samplePeak (off) <= static_cast<float> (settings (false).ceiling));
    const double gained = keel::test::integratedLufs (on, sampleRate) - keel::test::integratedLufs (off, sampleRate);
    CAPTURE (gained);
    CHECK (gained > 0.2);
}
