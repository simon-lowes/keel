#include "AllocationCounter.h"
#include "TestSignals.h"
#include "TruePeakInterpolator.h"
#include "TruePeakStage.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>

namespace
{
    constexpr int taps = keel::TruePeakStage::tapsPerPhase;
    constexpr double attenuation = keel::TruePeakStage::attenuationDb;

    float referencePeak (const keel::test::Buffer& buffer, int factor)
    {
        keel::TruePeakInterpolator reference;
        reference.prepare (static_cast<int> (buffer.size()), factor, taps, attenuation);
        float peak = 0.0f;
        for (std::size_t ch = 0; ch < buffer.size(); ++ch)
        {
            for (float s : buffer[ch])
                peak = std::max (peak, reference.push (static_cast<int> (ch), s));
            for (int n = 0; n < taps; ++n) // flush the tail
                peak = std::max (peak, reference.push (static_cast<int> (ch), 0.0f));
        }
        return peak;
    }
}

TEST_CASE ("TruePeakInterpolator finds the peak between samples", "[engine]")
{
    keel::TruePeakInterpolator interpolator;
    interpolator.prepare (1, 8, taps, attenuation);

    // A quarter-rate sine at 45 degrees: every sample is at 0.707 of the peak,
    // and the peak itself falls half-way between samples.
    float peak = 0.0f, sampled = 0.0f;
    for (int n = 0; n < 2000; ++n)
    {
        const auto x = static_cast<float> (0.5 * std::sin (std::numbers::pi * 0.5 * n + std::numbers::pi * 0.25));
        sampled = std::max (sampled, std::abs (x));
        const float p = interpolator.push (0, x);
        if (n > 200)
            peak = std::max (peak, p);
    }
    CHECK (std::abs (sampled - 0.3536f) < 1.0e-3f);
    CHECK (std::abs (peak - 0.5f) < 0.5f * 1.0e-3f); // within 0.01 dB
}

TEST_CASE ("TruePeakInterpolator grids nest: 8x lands on 32x points", "[engine]")
{
    keel::TruePeakInterpolator coarse, fine;
    coarse.prepare (1, 8, taps, attenuation);
    fine.prepare (1, 32, taps, attenuation);

    std::mt19937 random (5);
    std::uniform_real_distribution<float> noise (-1.0f, 1.0f);
    float coarseGrid[8], fineGrid[32];
    for (int n = 0; n < 500; ++n)
    {
        const float x = noise (random);
        coarse.push (0, x, coarseGrid);
        fine.push (0, x, fineGrid);
        for (int p = 0; p < 8; ++p)
            REQUIRE (std::abs (coarseGrid[p] - fineGrid[4 * p]) < 1.0e-6f);
    }
}

TEST_CASE ("TruePeakStage's margin covers the true peak a coarse grid misses", "[engine]")
{
    const int factor = GENERATE (4, 8, 16);
    CAPTURE (factor);
    const double margin = keel::TruePeakStage::marginFor (factor);

    std::mt19937 random (static_cast<unsigned> (factor));
    for (int trial = 0; trial < 20; ++trial)
    {
        auto buffer = keel::test::makeBandLimited (1, 4000, 48000.0, 23900.0, 1.0, random);
        const float coarse = referencePeak (buffer, factor);
        const float fine = referencePeak (buffer, 64);
        CAPTURE (trial, coarse, fine);
        REQUIRE (fine * margin <= coarse * (1.0f + 1.0e-6f));
    }
}

TEST_CASE ("TruePeakStage holds the true-peak ceiling", "[engine]")
{
    const int factor = GENERATE (4, 8, 16);
    const double sampleRate = GENERATE (44100.0, 96000.0);
    CAPTURE (factor, sampleRate);

    keel::TruePeakStage stage;
    stage.prepare (sampleRate, 2, 512, factor);
    const double ceiling = 0.7;
    stage.setCeiling (ceiling);

    std::mt19937 random (static_cast<unsigned> (factor * 7 + static_cast<int> (sampleRate)));
    auto buffer = keel::test::makeTorture (2, 120000, sampleRate, random);
    keel::test::appendSilence (buffer, 4000);
    keel::test::runInBlocks (stage, buffer, random, 700);

    CHECK (keel::test::samplePeak (buffer) <= static_cast<float> (ceiling));
    const float truePeak = referencePeak (buffer, 32);
    CAPTURE (20.0 * std::log10 (truePeak / ceiling));
    CHECK (truePeak <= static_cast<float> (ceiling) * (1.0f + 1.0e-5f));
}

TEST_CASE ("TruePeakStage is a pure delay below the ceiling", "[engine]")
{
    const int factor = GENERATE (1, 4, 8, 16);
    CAPTURE (factor);

    keel::TruePeakStage stage;
    stage.prepare (48000.0, 2, 256, factor);
    stage.setCeiling (1.0);

    std::mt19937 random (11);
    const auto input = keel::test::makeBandLimited (2, 20000, 48000.0, 18000.0, 0.5, random);
    auto output = input;
    keel::test::runInBlocks (stage, output, random, 256);

    const auto latency = static_cast<std::size_t> (stage.getLatencySamples());
    for (std::size_t ch = 0; ch < 2; ++ch)
        for (std::size_t n = latency; n < input[ch].size(); ++n)
            REQUIRE (output[ch][n] == input[ch][n - latency]);
}

TEST_CASE ("TruePeakStage doesn't allocate while processing", "[engine]")
{
    keel::TruePeakStage stage;
    stage.prepare (48000.0, 2, 512, 8);
    std::mt19937 random (9);
    auto buffer = keel::test::makeTorture (2, 2048, 48000.0, random);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };

    keel::test::AllocationCounter counter;
    stage.setCeiling (0.5);
    stage.process (pointers, 2, 2048);
    CHECK (counter.count() == 0);
}
