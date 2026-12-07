#include "AllocationCounter.h"
#include "LimiterChain.h"
#include "TestSignals.h"
#include "TruePeakInterpolator.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>

namespace
{
    float truePeakOf (const keel::test::Buffer& buffer, int factor)
    {
        keel::TruePeakInterpolator reference;
        reference.prepare (static_cast<int> (buffer.size()), factor, keel::TruePeakStage::tapsPerPhase, keel::TruePeakStage::attenuationDb);
        float peak = 0.0f;
        for (std::size_t ch = 0; ch < buffer.size(); ++ch)
        {
            for (float s : buffer[ch])
                peak = std::max (peak, reference.push (static_cast<int> (ch), s));
            for (int n = 0; n < keel::TruePeakStage::tapsPerPhase; ++n)
                peak = std::max (peak, reference.push (static_cast<int> (ch), 0.0f));
        }
        return peak;
    }

    keel::LimiterChain::Settings settingsFor (int oversampling, bool truePeak, int truePeakFactor, double ceiling)
    {
        keel::LimiterChain::Settings s;
        s.ceiling = ceiling;
        s.attackSeconds = 0.0015;
        s.releaseSeconds = 0.05;
        s.oversampling = oversampling;
        s.truePeak = truePeak;
        s.truePeakFactor = truePeakFactor;
        return s;
    }
}

TEST_CASE ("LimiterChain reports the latency it has, and nulls below the ceiling", "[engine]")
{
    const int oversampling = GENERATE (1, 2, 4, 8, 16, 32);
    const int truePeak = GENERATE (0, 4, 8, 16); // 0: off
    const double sampleRate = GENERATE (44100.0, 48000.0, 96000.0);
    CAPTURE (oversampling, truePeak, sampleRate);

    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    chain.setSettings (settingsFor (oversampling, truePeak > 0, std::max (truePeak, 4), 1.0));

    std::mt19937 random (17);
    const auto input = keel::test::makeBandLimited (2, 24000, sampleRate, 18000.0, 0.5, random);
    auto output = input;
    keel::test::runInBlocks (chain, output, random, 512);

    // The best-aligned delay is the reported one, and the null there is below -120 dBFS.
    const int reported = chain.getLatencySamples();
    auto errorAt = [&] (int delay)
    {
        double worst = 0.0;
        for (std::size_t ch = 0; ch < 2; ++ch)
            for (std::size_t n = 4000; n < input[ch].size(); ++n)
                worst = std::max (worst, std::abs (static_cast<double> (output[ch][n]) - input[ch][n - static_cast<std::size_t> (delay)]));
        return worst;
    };

    const double atReported = errorAt (reported);
    CAPTURE (reported, 20.0 * std::log10 (atReported + 1.0e-30));
    CHECK (atReported < 1.0e-6);
    CHECK (errorAt (reported - 1) > 1.0e-3);
    CHECK (errorAt (reported + 1) > 1.0e-3);
    CHECK (chain.latencyFor (chain.getSettings()) == reported);
}

TEST_CASE ("LimiterChain never crosses the ceiling", "[engine]")
{
    const int oversampling = GENERATE (1, 2, 4, 16, 32);
    const int truePeak = GENERATE (0, 4, 8, 16);
    const bool finePeaks = GENERATE (false, true);
    const bool tight = GENERATE (false, true);
    CAPTURE (oversampling, truePeak, finePeaks, tight);
    const double sampleRate = 44100.0;
    const double ceiling = 0.89; // -1 dB

    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    auto settings = settingsFor (oversampling, truePeak > 0, std::max (truePeak, 4), ceiling);
    settings.finePeaks = finePeaks;
    settings.tightTruePeak = tight;
    chain.setSettings (settings);

    std::mt19937 random (static_cast<unsigned> (oversampling * 31 + truePeak));
    auto buffer = keel::test::makeTorture (2, 100000, sampleRate, random);
    keel::test::appendSilence (buffer, 4000);
    keel::test::runInBlocks (chain, buffer, random, 1024);

    CHECK (keel::test::samplePeak (buffer) <= static_cast<float> (ceiling));
    CHECK (chain.getSafetyCatches() == 0);

    if (truePeak > 0)
    {
        const float tp16 = truePeakOf (buffer, 16);
        const float tp32 = truePeakOf (buffer, 32);
        CAPTURE (20.0 * std::log10 (tp32 / ceiling));
        CHECK (tp16 <= static_cast<float> (ceiling) * (1.0f + 1.0e-5f));
        CHECK (tp32 <= static_cast<float> (ceiling) * (1.0f + 1.0e-5f));
    }
}

TEST_CASE ("LimiterChain switches modes without allocating", "[engine]")
{
    keel::LimiterChain chain;
    chain.prepare (48000.0, 2, 512, 0.005, 0.1);
    std::mt19937 random (3);
    auto buffer = keel::test::makeTorture (2, 512, 48000.0, random);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };

    keel::test::AllocationCounter counter;
    for (int os : { 1, 2, 4, 8, 16, 32 })
        for (int tp : { 0, 4, 8, 16 })
        {
            chain.setSettings (settingsFor (os, tp > 0, std::max (tp, 4), 0.9));
            chain.process (pointers, 2, 512);
        }
    CHECK (counter.count() == 0);
}

TEST_CASE ("LimiterChain holds the true-peak ceiling over a long random run", "[.tpstress][tpstress]")
{
    std::mt19937 random (2027);
    std::uniform_real_distribution<double> unit (0.0, 1.0);
    constexpr int factors[] = { 1, 2, 4, 8, 16, 32 };
    constexpr int detectors[] = { 4, 8, 16 };

    for (int run = 0; run < 30; ++run)
    {
        const double sampleRate = unit (random) < 0.5 ? 44100.0 : 96000.0;
        keel::LimiterChain chain;
        chain.prepare (sampleRate, 2, 512, 0.001 + 0.009 * unit (random), 0.05);
        auto s = settingsFor (factors[random() % 6], true, detectors[random() % 3], 0.1 + 0.9 * unit (random));
        s.attackSeconds = 0.005 * unit (random);
        s.holdSeconds = 0.05 * unit (random);
        s.releaseSeconds = 0.0005 + unit (random);
        s.lowEndHold = unit (random) < 0.5 ? 0.0 : unit (random);
        s.releaseAdaptivity = unit (random);
        s.ride = unit (random) < 0.5 ? 0.0 : unit (random);
        s.clipBalance = unit (random) < 0.5 ? 0.0 : unit (random);
        s.clipKnee = unit (random);
        s.clipOrder = 1 + static_cast<int> (random() % 2);
        s.finePeaks = unit (random) < 0.5;
        s.tightTruePeak = unit (random) < 0.5;
        s.lookaheadSeconds = unit (random) < 0.5 ? 0.0 : 0.0001 + 0.01 * unit (random); // shortened, or clamped to the prepared length
        chain.setSettings (s);
        CAPTURE (run, sampleRate, s.oversampling, s.truePeakFactor, s.ceiling, s.clipBalance, s.clipKnee, s.clipOrder, s.finePeaks, s.tightTruePeak, s.lookaheadSeconds);

        auto buffer = keel::test::makeTorture (2, static_cast<int> (sampleRate * 2), sampleRate, random);
        keel::test::appendSilence (buffer, 8000);
        keel::test::runInBlocks (chain, buffer, random, 512);

        REQUIRE (chain.getSafetyCatches() == 0);
        REQUIRE (truePeakOf (buffer, 32) <= static_cast<float> (s.ceiling) * (1.0f + 1.0e-5f));
    }
}
