// The scorecard's quality measures, checked on signals whose answer is known,
// so a figure in docs/SCORECARD.md means what it says.

#include "LimiterChain.h"
#include "QualityMeasures.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace keel::test;

TEST_CASE ("Clean two tones show no intermodulation", "[measures]")
{
    const double fs = 48000.0;
    auto smpte = makeTwoTone (1, imdFftSize * 2, fs, 60.0, 0.8, 7000.0, 0.2);
    CHECK (smpteImdDb (smpte[0], fs, 60.0, 7000.0) < -120.0);

    auto twin = makeTwoTone (1, imdFftSize * 2, fs, 19000.0, 0.45, 20000.0, 0.45);
    const auto r = twinToneImd (twin[0], fs, 19000.0, 20000.0);
    CHECK (r.difference < -120.0);
    CHECK (r.everything < -120.0);
}

TEST_CASE ("Known intermodulation reads back at the right level", "[measures]")
{
    // Add the 7 kHz ± 60 Hz sidebands at −40 dB each relative to the 7 kHz tone:
    // two of them sum to −37 dB.
    const double fs = 48000.0;
    auto x = makeTwoTone (1, imdFftSize * 2, fs, 60.0, 0.8, 7000.0, 0.2);
    const double f1 = onBin (60.0, fs), f2 = onBin (7000.0, fs);
    for (std::size_t n = 0; n < x[0].size(); ++n)
        for (double f : { f2 - f1, f2 + f1 })
            x[0][n] += static_cast<float> (0.002 * std::sin (2.0 * std::numbers::pi * f * static_cast<double> (n) / fs));
    CHECK (smpteImdDb (x[0], fs, 60.0, 7000.0) == Catch::Approx (-36.99).margin (0.05));
}

TEST_CASE ("A pure gain keeps the envelope exactly", "[measures]")
{
    const double fs = 48000.0;
    auto input = makeDrumLoop (2, static_cast<int> (fs * 2), fs);
    auto output = input;
    for (auto& channel : output)
        for (auto& v : channel)
            v *= 0.5f;
    CHECK (envelopeErrorDb (input, output, fs) < 1.0e-6);
    CHECK (crestFactorDb (output) == Catch::Approx (crestFactorDb (input)).margin (1.0e-6));
}

TEST_CASE ("The tonal mix is the drum loop plus sustained parts, peaking at 1", "[measures]")
{
    const double fs = 48000.0;
    const auto mix = makeMix (2, static_cast<int> (fs * 4), fs);
    REQUIRE (samplePeak (mix) == Catch::Approx (1.0f));
    CHECK (mix == makeMix (2, static_cast<int> (fs * 4), fs)); // deterministic
    CHECK (mix[0] != mix[1]);                                 // not dual mono

    // The pad and bass fill the space between hits, so the crest factor is lower
    // than the drums' alone, and the low end (pitched bass) is still there.
    const auto drums = makeDrumLoop (2, static_cast<int> (fs * 4), fs);
    CHECK (crestFactorDb (mix) < crestFactorDb (drums) - 1.0);
    CHECK (crestFactorDb (mix) > 6.0);
}

TEST_CASE ("Flattening the onsets raises the envelope error", "[measures]")
{
    const double fs = 48000.0;
    auto input = makeDrumLoop (2, static_cast<int> (fs * 2), fs);
    REQUIRE (samplePeak (input) == Catch::Approx (1.0f));

    auto clipped = input;
    for (auto& channel : clipped)
        for (auto& v : channel)
            v = std::clamp (v, -0.3f, 0.3f);
    CHECK (envelopeErrorDb (input, clipped, fs) > 0.5);
    CHECK (crestFactorDb (clipped) < crestFactorDb (input) - 3.0);
}

TEST_CASE ("The limiter's own envelope error grows with how hard it's driven", "[measures]")
{
    const double fs = 48000.0;
    auto measure = [fs] (double driveDb)
    {
        keel::LimiterChain chain;
        chain.prepare (fs, 2, 512, 0.005, 0.1);
        keel::LimiterChain::Settings s;
        s.ceiling = 0.89;
        s.lowEndHold = 1.0;
        chain.setSettings (s);

        auto input = makeDrumLoop (2, static_cast<int> (fs * 3), fs);
        const float gain = static_cast<float> (0.89 * std::pow (10.0, driveDb / 20.0));
        for (auto& channel : input)
            for (auto& v : channel)
                v *= gain;
        auto output = input;
        const int latency = chain.getLatencySamples();
        appendSilence (output, latency);
        std::mt19937 random (3);
        runInBlocks (chain, output, random, 512);
        for (auto& channel : output)
            channel.erase (channel.begin(), channel.begin() + latency);
        return envelopeErrorDb (input, output, fs, static_cast<std::size_t> (fs * 0.5));
    };

    const double none = measure (-3.0), some = measure (6.0), lots = measure (12.0);
    CHECK (none < 1.0e-3);
    CHECK (some > none);
    CHECK (lots > some);
}
