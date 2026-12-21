#include "AllocationCounter.h"
#include "FirDesign.h"
#include "TestSignals.h"
#include "TruePeakInterpolator.h"
#include "TruePeakStage.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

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

//==============================================================================
// Tight mode: a cubic bound per grid interval (see TruePeakStage).

TEST_CASE ("TruePeakStage::cubicPeak finds a cubic's largest magnitude on an interval", "[engine]")
{
    // p(u) = 1 - 3 (u - 0.3)^2 + 0.5 (u - 0.3)^3: a maximum of 1 at u = 0.3.
    const auto p = [] (double u) { const double v = u - 0.3; return 1.0 - 3.0 * v * v + 0.5 * v * v * v; };
    CHECK (std::abs (keel::TruePeakStage::cubicPeak (p (-1), p (0), p (1), p (2), 0.0, 1.0) - 1.0) < 1.0e-12);
    // On [1, 2] it falls away, so the larger end (p(1)) is the answer.
    CHECK (std::abs (keel::TruePeakStage::cubicPeak (p (-1), p (0), p (1), p (2), 1.0, 2.0) - std::abs (p (2))) < 1.0e-12);

    // Negative peaks count by magnitude: q(u) = -2 + (u - 1.6)^2 has |q| = 2 at u = 1.6.
    const auto q = [] (double u) { const double v = u - 1.6; return -2.0 + v * v; };
    CHECK (std::abs (keel::TruePeakStage::cubicPeak (q (-1), q (0), q (1), q (2), 1.0, 2.0) - 2.0) < 1.0e-12);

    // A straight line peaks at an end.
    CHECK (keel::TruePeakStage::cubicPeak (-1.0, 0.0, 1.0, 2.0, 0.0, 1.0) == 1.0);
}

TEST_CASE ("TruePeakStage's tight margins are smaller than the grid margins", "[engine]")
{
    const auto dB = [] (double gain) { return -20.0 * std::log10 (gain); };
    CHECK (dB (keel::TruePeakStage::tightMarginFor (4)) < 0.25);
    CHECK (dB (keel::TruePeakStage::tightMarginFor (8)) < 0.015);
    CHECK (dB (keel::TruePeakStage::tightMarginFor (16)) < 0.002);
    for (int factor : { 4, 8, 16 })
    {
        CAPTURE (factor);
        CHECK (keel::TruePeakStage::tightMarginFor (factor) > keel::TruePeakStage::marginFor (factor));
        CHECK (keel::TruePeakStage::tightErrorFor (factor, false) < keel::TruePeakStage::tightErrorFor (factor, true));
    }
    CHECK (keel::TruePeakStage::tightMarginFor (1) == 1.0);
}

TEST_CASE ("TruePeakStage in tight mode holds the true-peak ceiling and uses the headroom", "[engine]")
{
    const int factor = GENERATE (4, 8, 16);
    const double sampleRate = GENERATE (44100.0, 96000.0);
    CAPTURE (factor, sampleRate);

    keel::TruePeakStage stage;
    stage.prepare (sampleRate, 2, 512, factor);
    const double ceiling = 0.7;
    stage.setCeiling (ceiling);
    stage.setTight (true);

    std::mt19937 random (static_cast<unsigned> (factor * 7 + static_cast<int> (sampleRate)));
    auto buffer = keel::test::makeTorture (2, 120000, sampleRate, random);
    keel::test::appendSilence (buffer, 4000);
    keel::test::runInBlocks (stage, buffer, random, 700);

    CHECK (keel::test::samplePeak (buffer) <= static_cast<float> (ceiling));
    const float truePeak = referencePeak (buffer, 64);
    const double underDb = -20.0 * std::log10 (truePeak / ceiling);
    CAPTURE (underDb);
    CHECK (truePeak <= static_cast<float> (ceiling) * (1.0f + 1.0e-5f));
    // Unused headroom: no more than the tight margin (plus a little), well under the grid margin.
    CHECK (underDb <= -20.0 * std::log10 (keel::TruePeakStage::tightMarginFor (factor)) + 0.01);
}

TEST_CASE ("TruePeakStage in tight mode holds band-limited noise up to Nyquist", "[engine]")
{
    // The hardest case for any interpolation bound: content right up to the
    // reconstruction's band edge, driven well over the ceiling.
    const int factor = GENERATE (4, 8, 16);
    CAPTURE (factor);
    for (int trial = 0; trial < 6; ++trial)
    {
        std::mt19937 random (static_cast<unsigned> (100 * factor + trial));
        keel::TruePeakStage stage;
        stage.prepare (48000.0, 1, 256, factor);
        stage.setCeiling (0.5);
        stage.setTight (true);
        auto buffer = keel::test::makeBandLimited (1, 24000, 48000.0, 23900.0, 2.0, random);
        keel::test::appendSilence (buffer, 2000);
        keel::test::runInBlocks (stage, buffer, random, 256);
        const float truePeak = referencePeak (buffer, 64);
        CAPTURE (trial, 20.0 * std::log10 (truePeak / 0.5));
        REQUIRE (truePeak <= 0.5f * (1.0f + 1.0e-5f));
    }
}

TEST_CASE ("TruePeakStage in tight mode is a pure delay below the ceiling, with the same latency", "[engine]")
{
    const int factor = GENERATE (4, 8, 16);
    CAPTURE (factor);

    keel::TruePeakStage stage, plain;
    stage.prepare (48000.0, 2, 256, factor);
    plain.prepare (48000.0, 2, 256, factor);
    stage.setCeiling (1.0);
    stage.setTight (true);
    CHECK (stage.getLatencySamples() == plain.getLatencySamples());

    std::mt19937 random (11);
    // 0.5 peak: under the ceiling even between samples.
    const auto input = keel::test::makeBandLimited (2, 20000, 48000.0, 18000.0, 0.5, random);
    auto output = input;
    keel::test::runInBlocks (stage, output, random, 256);

    const auto latency = static_cast<std::size_t> (stage.getLatencySamples());
    for (std::size_t ch = 0; ch < 2; ++ch)
        for (std::size_t n = latency; n < input[ch].size(); ++n)
            REQUIRE (output[ch][n] == input[ch][n - latency]);
}

TEST_CASE ("TruePeakStage in tight mode doesn't allocate", "[engine]")
{
    keel::TruePeakStage stage;
    stage.prepare (48000.0, 2, 512, 8);
    std::mt19937 random (9);
    auto buffer = keel::test::makeTorture (2, 2048, 48000.0, random);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };

    keel::test::AllocationCounter counter;
    stage.setTight (true);
    stage.setCeiling (0.5);
    stage.process (pointers, 2, 2048);
    CHECK (counter.count() == 0);
}

TEST_CASE ("TruePeakStage holds the ceiling while tight mode is switched on and off", "[engine]")
{
    const int factor = GENERATE (4, 8, 16);
    CAPTURE (factor);

    keel::TruePeakStage stage;
    stage.prepare (44100.0, 2, 512, factor);
    const double ceiling = 0.7;
    stage.setCeiling (ceiling);

    std::mt19937 random (static_cast<unsigned> (factor + 5));
    auto buffer = keel::test::makeTorture (2, 60000, 44100.0, random);
    keel::test::appendSilence (buffer, 4000);
    bool tight = false;
    for (std::size_t start = 0; start < buffer[0].size(); start += 333)
    {
        const int count = static_cast<int> (std::min<std::size_t> (333, buffer[0].size() - start));
        float* pointers[] = { buffer[0].data() + start, buffer[1].data() + start };
        stage.setTight (tight = ! tight);
        stage.process (pointers, 2, count);
    }

    const float truePeak = referencePeak (buffer, 64);
    CAPTURE (20.0 * std::log10 (truePeak / ceiling));
    CHECK (truePeak <= static_cast<float> (ceiling) * (1.0f + 1.0e-5f));
}

TEST_CASE ("TruePeakInterpolator gives the same bits as one phase at a time", "[engine]")
{
    // The phases are summed side by side; each must still be the plain dot
    // product of the window with that phase's kernel, term by term in order.
    const int factor = GENERATE (4, 5, 8, 16, 32);
    const int tapsPerPhase = GENERATE (24, 64);
    CAPTURE (factor, tapsPerPhase);

    keel::TruePeakInterpolator interpolator;
    interpolator.prepare (1, factor, tapsPerPhase, attenuation);

    const int windowLength = tapsPerPhase + 1;
    const double halfWidth = 0.5 * tapsPerPhase;
    const double beta = keel::fir::kaiserBeta (attenuation);
    std::vector<double> kernel (static_cast<std::size_t> (factor * windowLength));
    for (int p = 0; p < factor; ++p)
        for (int i = 0; i < windowLength; ++i)
        {
            const double t = static_cast<double> (tapsPerPhase - i) - halfWidth + static_cast<double> (p) / factor;
            kernel[static_cast<std::size_t> (p * windowLength + i)] = keel::fir::sinc (t) * keel::fir::kaiserAt (t, halfWidth, beta);
        }

    std::mt19937 random (3);
    const auto input = keel::test::makeTorture (1, 3000, 44100.0, random)[0];
    std::vector<double> window (static_cast<std::size_t> (windowLength), 0.0); // oldest first
    std::vector<double> grid (static_cast<std::size_t> (factor));
    bool same = true;
    for (float sample : input)
    {
        std::rotate (window.begin(), window.begin() + 1, window.end());
        window.back() = sample;

        const float peak = interpolator.push (0, sample, grid.data());
        double expectedPeak = std::abs (window[static_cast<std::size_t> (tapsPerPhase / 2)]);
        same = same && grid[0] == window[static_cast<std::size_t> (tapsPerPhase / 2)];
        for (int p = 1; p < factor; ++p)
        {
            double sum = 0.0;
            for (int i = 0; i < windowLength; ++i)
                sum += kernel[static_cast<std::size_t> (p * windowLength + i)] * window[static_cast<std::size_t> (i)];
            same = same && grid[static_cast<std::size_t> (p)] == sum;
            expectedPeak = std::max (expectedPeak, std::abs (sum));
        }
        same = same && peak == static_cast<float> (expectedPeak);
    }
    CHECK (same);
}

TEST_CASE ("TruePeakStage handles detectFactor == 2 in tight mode without buffer overflow", "[engine][regression]")
{
    keel::TruePeakStage stage;
    stage.prepare (48000.0, 2, 128, 2);
    REQUIRE (stage.getDetectFactor() == 2);
    const double ceiling = 0.7;
    stage.setCeiling (ceiling);
    stage.setTight (true);

    std::mt19937 random (42);
    auto buffer = keel::test::makeTorture (2, 8192, 48000.0, random);
    keel::test::appendSilence (buffer, 1024);
    keel::test::runInBlocks (stage, buffer, random, 128);

    for (const auto& ch : buffer)
        for (float sample : ch)
            REQUIRE (std::isfinite (sample));
    CHECK (keel::test::samplePeak (buffer) <= static_cast<float> (ceiling));
    CHECK (stage.getSafetyCatches() == 0);
}
