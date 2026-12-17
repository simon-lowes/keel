#include "AllocationCounter.h"
#include "Clipper.h"
#include "LimiterChain.h"
#include "Oversampler.h"
#include "Measurements.h"
#include "TestSignals.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <complex>
#include <cstdio>

using keel::test::aliasingDb;
using keel::test::testBin;

TEST_CASE ("Clipper antiderivatives match the curve", "[engine]")
{
    const double knee = GENERATE (0.0, 0.1, 0.5, 1.0);
    const double k = 0.5 * knee;
    CAPTURE (knee);

    constexpr double h = 1.0e-5;
    double previous = keel::Clipper::curve (-6.0, k);
    for (double u = -6.0; u <= 6.0; u += 0.001)
    {
        CAPTURE (u);
        const double y = keel::Clipper::curve (u, k);
        CHECK (std::abs (y) <= 1.0 + 1.0e-12);
        CHECK (y >= previous - 1.0e-12); // monotonic
        CHECK (std::abs (y - previous) <= 0.001 + 1.0e-12); // continuous, slope <= 1
        previous = y;

        // R1' = r and R2' = R1, by central differences (away from the kinks).
        const double a = std::abs (u);
        if (std::abs (a - (1.0 - k)) < 2.0 * h || std::abs (a - (1.0 + k)) < 2.0 * h)
            continue;
        const double d1 = (keel::Clipper::residual1 (u + h, k) - keel::Clipper::residual1 (u - h, k)) / (2.0 * h);
        const double d2 = (keel::Clipper::residual2 (u + h, k) - keel::Clipper::residual2 (u - h, k)) / (2.0 * h);
        CHECK (std::abs (d1 - keel::Clipper::residual (u, k)) < 1.0e-6);
        CHECK (std::abs (d2 - keel::Clipper::residual1 (u, k)) < 1.0e-6);

        if (std::abs (u) <= 1.0 - k)
            CHECK (y == u);
    }
}

TEST_CASE ("Clipper leaves everything below its knee untouched", "[engine]")
{
    const int order = GENERATE (0, 1, 2);
    const double knee = GENERATE (0.0, 0.4, 1.0);
    CAPTURE (order, knee);

    keel::Clipper clipper;
    clipper.prepare (2);
    clipper.setThreshold (0.8);
    clipper.setKnee (knee);
    clipper.setOrder (order);

    std::mt19937 random (5);
    const double below = 0.8 * (1.0 - 0.5 * knee) * 0.999;
    const auto input = keel::test::makeBandLimited (2, 20000, 48000.0, 20000.0, below, random);
    auto output = input;
    keel::test::runInBlocks (clipper, output, random, 300);
    CHECK (output == input);
}

TEST_CASE ("Clipper follows its curve on slow signals", "[engine]")
{
    const int order = GENERATE (1, 2);
    const double knee = GENERATE (0.0, 0.6);
    CAPTURE (order, knee);

    keel::Clipper clipper;
    clipper.prepare (1);
    clipper.setThreshold (0.5);
    clipper.setKnee (knee);
    clipper.setOrder (order);

    // A 20 Hz sine at 48 kHz, 4x over threshold. On a slow signal ADAA is the
    // curve's residual evaluated half a sample (order 1) or one sample (order 2)
    // late, added to the dry input.
    constexpr int length = 9600;
    constexpr double t = 0.5;
    std::vector<float> signal (length);
    for (int n = 0; n < length; ++n)
        signal[static_cast<std::size_t> (n)] = static_cast<float> (2.0 * std::sin (2.0 * std::numbers::pi * 20.0 * n / 48000.0));
    const auto input = signal;
    float* p[] = { signal.data() };
    clipper.process (p, 1, length);

    double worst = 0.0, peak = 0.0;
    for (std::size_t n = 2; n < signal.size(); ++n)
    {
        const double lagged = order == 1 ? 0.5 * (input[n] + input[n - 1]) : static_cast<double> (input[n - 1]);
        const double expected = input[n] + t * keel::Clipper::residual (lagged / t, 0.5 * knee);
        worst = std::max (worst, std::abs (signal[n] - expected));
        peak = std::max (peak, static_cast<double> (std::abs (signal[n])));
    }
    CAPTURE (worst, peak);
    CHECK (worst < 1.0e-3); // a wrong lag would be off by 3e-3 to 5e-3
    CHECK (peak < t * 1.02); // the lag lets the top poke only slightly above the threshold
}

TEST_CASE ("ADAA cuts aliasing well below plain clipping", "[engine]")
{
    const double knee = GENERATE (0.0, 0.5);
    CAPTURE (knee);

    for (int factor : { 1, 2, 4 })
    {
        const double plain = aliasingDb (0, factor, knee, testBin, 4.0);
        const double first = aliasingDb (1, factor, knee, testBin, 4.0);
        const double second = aliasingDb (2, factor, knee, testBin, 4.0);
        CAPTURE (factor, plain, first, second);
        CHECK (first < plain - 6.0);
        CHECK (second < first);
    }

    // More oversampling always helps.
    CHECK (aliasingDb (1, 4, knee, testBin, 4.0) < aliasingDb (1, 2, knee, testBin, 4.0));
    CHECK (aliasingDb (1, 2, knee, testBin, 4.0) < aliasingDb (1, 1, knee, testBin, 4.0));
}

TEST_CASE ("Clipper exact pieces agree with the subtracted second-order form", "[engine]")
{
    // Where the points are far apart the subtracted form is well conditioned,
    // so the closed form must give the same answer; where they coincide it must
    // reduce to the static curve's residual.
    const double knee = GENERATE (0.0, 0.3, 1.0);
    const double k = 0.5 * knee;
    CAPTURE (knee);

    auto subtracted = [k] (double u0, double u1, double u2)
    {
        auto divided = [k] (double x, double y) { return (keel::Clipper::residual2 (x, k) - keel::Clipper::residual2 (y, k)) / (x - y); };
        return 2.0 / (u0 - u2) * (divided (u0, u1) - divided (u1, u2));
    };

    std::mt19937 random (5);
    std::uniform_real_distribution<double> unit (0.0, 1.0);
    int checked = 0;
    for (int trial = 0; trial < 20000; ++trial)
    {
        const double u0 = -6.0 + 12.0 * unit (random);
        const double u1 = u0 + (unit (random) < 0.5 ? -1.0 : 1.0) * (0.05 + 0.2 * unit (random));
        const double u2 = u1 + (unit (random) < 0.5 ? -1.0 : 1.0) * (0.05 + 0.2 * unit (random));
        if (std::abs (u0 - u2) < 0.05)
            continue;
        double r = 0.0;
        if (! keel::Clipper::samePieceSecondOrder (u0, u1, u2, k, r))
            continue;
        CAPTURE (u0, u1, u2);
        CHECK (std::abs (r - subtracted (u0, u1, u2)) < 1.0e-9);
        ++checked;
    }
    CHECK (checked > 5000);

    for (double u = -6.0; u <= 6.0; u += 0.01)
    {
        double r = 0.0;
        REQUIRE (keel::Clipper::samePieceSecondOrder (u, u, u, k, r));
        CHECK (std::abs (r - keel::Clipper::residual (u, k)) < 1.0e-12);
    }

    // Points on different pieces are left to the general form.
    double r = 0.0;
    CHECK_FALSE (keel::Clipper::samePieceSecondOrder (0.5 - k, 1.5 + k, 1.6 + k, k, r));
    CHECK_FALSE (keel::Clipper::samePieceSecondOrder (2.0 + k, 1.9 + k, -2.0 - k, k, r));
}

TEST_CASE ("At 32x the clipper aliases no more than at 16x", "[engine]")
{
    // Order 2 at 32x uses the exact pieces; without them the subtracted form's
    // rounding left +12 dB at 32x 15 dB worse than at 16x.
    const double knee = GENERATE (0.0, 0.5, 1.0);
    const double overDb = GENERATE (6.0, 12.0);
    CAPTURE (knee, overDb);
    const double amplitude = std::pow (10.0, overDb / 20.0);
    const double at16 = aliasingDb (2, 16, knee, testBin, amplitude);
    const double at32 = aliasingDb (2, 32, knee, testBin, amplitude);
    CAPTURE (at16, at32);
    CHECK (at32 <= at16 + 0.5);
}

TEST_CASE ("Exact clip cuts aliasing at 16x and keeps it at lower factors", "[engine]")
{
    // LimiterChain::Settings::exactClip: the closed-form second order at every
    // factor. Measured: 16x gains 4 to 25 dB; 8x gains up to 10 dB on soft knees.
    const double knee = GENERATE (0.0, 0.5, 1.0);
    const double overDb = GENERATE (6.0, 12.0);
    CAPTURE (knee, overDb);
    const double amplitude = std::pow (10.0, overDb / 20.0);
    for (int factor : { 1, 2, 4, 8, 16 })
    {
        const double before = aliasingDb (2, factor, knee, testBin, amplitude);
        const double exact = aliasingDb (2, factor, knee, testBin, amplitude, true);
        CAPTURE (factor, before, exact);
        CHECK (exact <= before + 0.5);
    }
    CHECK (aliasingDb (2, 16, knee, testBin, amplitude, true) < -135.0);
}

TEST_CASE ("Clipper aliasing table", "[.report][report]")
{
    // Prints the table in docs/measurements/clipper-aliasing.md.
    for (double knee : { 0.0, 0.5, 1.0 })
        for (double overDb : { 6.0, 12.0 })
        {
            const double amplitude = std::pow (10.0, overDb / 20.0);
            std::printf ("knee %.1f, %+.0f dB over:\n", knee, overDb);
            for (int factor : { 1, 2, 4, 8, 16, 32 })
                std::printf ("  %2dx  plain %7.1f  ADAA1 %7.1f  ADAA2 %7.1f  exact clip %7.1f dB\n", factor,
                             aliasingDb (0, factor, knee, testBin, amplitude),
                             aliasingDb (1, factor, knee, testBin, amplitude),
                             aliasingDb (2, factor, knee, testBin, amplitude),
                             aliasingDb (2, factor, knee, testBin, amplitude, true));
        }
}

using namespace keel::test;

namespace
{
    keel::LimiterChain::Settings clipSettings (int oversampling, int truePeak, double balance, double knee, int order)
    {
        keel::LimiterChain::Settings s;
        s.ceiling = 0.89;
        s.oversampling = oversampling;
        s.truePeak = truePeak > 0;
        s.truePeakFactor = std::max (truePeak, 4);
        s.clipBalance = balance;
        s.clipKnee = knee;
        s.clipOrder = order;
        return s;
    }
}

TEST_CASE ("Clip balance 0 sounds exactly like no clipper", "[engine]")
{
    const int oversampling = GENERATE (1, 4);
    CAPTURE (oversampling);
    std::mt19937 random (9);
    const auto input = keel::test::makeTorture (2, 30000, 44100.0, random);

    auto run = [&] (const keel::LimiterChain::Settings& s)
    {
        keel::LimiterChain chain;
        chain.prepare (44100.0, 2, 512, 0.005, 0.1);
        chain.setSettings (s);
        auto buffer = input;
        std::mt19937 blocks (1);
        keel::test::runInBlocks (chain, buffer, blocks, 512);
        return buffer;
    };

    keel::LimiterChain::Settings plain;
    plain.ceiling = 0.89;
    plain.oversampling = oversampling;
    CHECK (run (plain) == run (clipSettings (oversampling, 0, 0.0, 1.0, 2)));
}

TEST_CASE ("LimiterChain with the clipper never crosses the ceiling", "[engine]")
{
    const int oversampling = GENERATE (1, 2, 4, 16);
    const int truePeak = GENERATE (0, 8);
    const double balance = GENERATE (0.5, 1.0);
    const double knee = GENERATE (0.0, 1.0);
    const int order = GENERATE (1, 2);
    CAPTURE (oversampling, truePeak, balance, knee, order);

    keel::LimiterChain chain;
    chain.prepare (44100.0, 2, 512, 0.005, 0.1);
    chain.setSettings (clipSettings (oversampling, truePeak, balance, knee, order));

    std::mt19937 random (static_cast<unsigned> (oversampling * 7 + truePeak + order));
    auto buffer = keel::test::makeTorture (2, 60000, 44100.0, random);
    keel::test::appendSilence (buffer, 4000);
    keel::test::runInBlocks (chain, buffer, random, 1024);

    CHECK (keel::test::samplePeak (buffer) <= 0.89f);
}

TEST_CASE ("Clip balance moves peak reduction from the limiter to the clipper", "[engine]")
{
    // A 1 kHz sine 6 dB over the ceiling, with true peak off and 4x oversampling.
    const double sampleRate = 48000.0;
    auto limiterGainAt = [&] (double balance)
    {
        keel::LimiterChain chain;
        chain.prepare (sampleRate, 1, 512, 0.005, 0.1);
        chain.setSettings (clipSettings (4, 0, balance, 0.0, 1));

        std::vector<float> signal (48000);
        for (std::size_t n = 0; n < signal.size(); ++n)
            signal[n] = static_cast<float> (0.89 * 2.0 * std::sin (2.0 * std::numbers::pi * 1000.0 * static_cast<double> (n) / sampleRate));
        float* p[] = { signal.data() };
        for (int start = 0; start + 512 <= 48000; start += 512)
        {
            float* q[] = { p[0] + start };
            chain.process (q, 1, 512);
        }
        return 20.0 * std::log10 (chain.getPeakStage().getCurrentGain());
    };

    const double none = limiterGainAt (0.0);
    const double threeQuarters = limiterGainAt (0.75); // clip threshold 3 dB above the target
    const double full = limiterGainAt (1.0);
    CAPTURE (none, threeQuarters, full);
    CHECK (none < -5.5);                                    // the limiter takes the whole 6 dB
    CHECK ((threeQuarters > -3.5 && threeQuarters < -2.5)); // an even split
    CHECK (full > -0.5);                                    // the clipper takes nearly everything
}

TEST_CASE ("LimiterChain switches the clipper without allocating", "[engine]")
{
    keel::LimiterChain chain;
    chain.prepare (48000.0, 2, 512, 0.005, 0.1);
    std::mt19937 random (4);
    auto buffer = keel::test::makeTorture (2, 512, 48000.0, random);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };

    keel::test::AllocationCounter counter;
    for (int os : { 1, 4, 16 })
        for (double balance : { 0.0, 0.5, 1.0 })
            for (int order : { 1, 2 })
            {
                for (bool exact : { false, true })
                {
                    auto s = clipSettings (os, 8, balance, 0.5, order);
                    s.exactClip = exact;
                    chain.setSettings (s);
                    chain.process (pointers, 2, 512);
                }
            }
    CHECK (counter.count() == 0);
}

TEST_CASE ("LimiterChain with Exact clip keeps its ceiling and latency", "[engine]")
{
    const int oversampling = GENERATE (1, 4, 16);
    const int truePeak = GENERATE (0, 8);
    const double knee = GENERATE (0.0, 1.0);
    CAPTURE (oversampling, truePeak, knee);

    auto settings = clipSettings (oversampling, truePeak, 1.0, knee, 2);
    settings.exactClip = true;
    keel::LimiterChain chain;
    chain.prepare (44100.0, 2, 512, 0.005, 0.1);
    chain.setSettings (settings);
    auto without = settings;
    without.exactClip = false;
    CHECK (chain.getLatencySamples() == chain.latencyFor (without));

    std::mt19937 random (static_cast<unsigned> (oversampling * 5 + truePeak) + (knee > 0.0 ? 1u : 0u));
    auto buffer = keel::test::makeTorture (2, 60000, 44100.0, random);
    keel::test::appendSilence (buffer, 4000);
    keel::test::runInBlocks (chain, buffer, random, 1024);
    CHECK (keel::test::samplePeak (buffer) <= 0.89f);
}

TEST_CASE ("Exact clip changes nothing at 32x, where the pieces were already exact", "[engine]")
{
    std::mt19937 random (13);
    const auto input = keel::test::makeTorture (2, 20000, 44100.0, random);
    auto run = [&] (bool exact)
    {
        auto s = clipSettings (32, 0, 1.0, 0.5, 2);
        s.exactClip = exact;
        keel::LimiterChain chain;
        chain.prepare (44100.0, 2, 512, 0.005, 0.1);
        chain.setSettings (s);
        auto buffer = input;
        std::mt19937 blocks (1);
        keel::test::runInBlocks (chain, buffer, blocks, 512);
        return buffer;
    };
    CHECK (run (false) == run (true));
}
