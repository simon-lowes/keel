#include "AllocationCounter.h"
#include "BandSplitter.h"
#include "LimiterChain.h"
#include "PeakLimiter.h"
#include "SlowStage.h"
#include "TestSignals.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <numbers>

namespace
{
    constexpr double pi = std::numbers::pi;

    /** Amplitude of one frequency over a stretch (least squares of sine and cosine, assuming a whole number of cycles). */
    double amplitudeAt (const std::vector<float>& signal, std::size_t from, std::size_t to, double sampleRate, double frequency)
    {
        double s = 0.0, c = 0.0;
        for (std::size_t n = from; n < to; ++n)
        {
            const double w = 2.0 * pi * frequency * static_cast<double> (n) / sampleRate;
            s += signal[n] * std::sin (w);
            c += signal[n] * std::cos (w);
        }
        return 2.0 * std::hypot (s, c) / static_cast<double> (to - from);
    }

    keel::test::Buffer twoTone (int samples, double sampleRate, double f1, double a1, double f2, double a2)
    {
        auto buffer = keel::test::makeBuffer (2, samples);
        for (auto& channel : buffer)
            for (int n = 0; n < samples; ++n)
                channel[static_cast<std::size_t> (n)] = static_cast<float> (a1 * std::sin (2.0 * pi * f1 * n / sampleRate)
                                                                             + a2 * std::sin (2.0 * pi * f2 * n / sampleRate));
        return buffer;
    }

    double steadySlowGainDb (const keel::SlowStage::Settings& settings, keel::test::Buffer buffer)
    {
        keel::SlowStage slow;
        slow.prepare (48000.0);
        slow.setSettings (settings);
        std::mt19937 random (2);
        keel::test::runInBlocks (slow, buffer, random, 256);
        return 20.0 * std::log10 (slow.getCurrentGain());
    }
}

TEST_CASE ("BandSplitter regions add up flat, and unit weights change nothing", "[engine][detection]")
{
    const double sampleRate = 48000.0;
    const double frequency = GENERATE (30.0, 150.0, 1000.0, 5000.0, 15000.0);
    CAPTURE (frequency);

    keel::BandSplitter splitter;
    splitter.prepare (sampleRate);
    std::vector<float> sum;
    for (int n = 0; n < 48000; ++n)
    {
        const double x = std::sin (2.0 * pi * frequency * n / sampleRate);
        const auto b = splitter.process (x);
        sum.push_back (static_cast<float> (b.low + b.mid + b.high));
    }
    // The LR4 tree sums to an all-pass: same level at every frequency.
    const double level = amplitudeAt (sum, 24000, 48000, sampleRate, frequency);
    CHECK (std::abs (20.0 * std::log10 (level)) < 0.05);

    keel::BandSplitter other;
    other.prepare (sampleRate);
    std::mt19937 random (1);
    std::uniform_real_distribution<double> noise (-1.0, 1.0);
    for (int n = 0; n < 1000; ++n)
        CHECK (other.weightFactor (noise (random), 1.0, 1.0, 1.0) == 1.0);
}

TEST_CASE ("BandSplitter puts each tone in its own region", "[engine][detection]")
{
    const double sampleRate = 48000.0;
    struct Case { double frequency; int region; };
    const auto c = GENERATE (Case { 50.0, 0 }, Case { 1000.0, 1 }, Case { 12000.0, 2 });
    CAPTURE (c.frequency);

    keel::BandSplitter splitter;
    splitter.prepare (sampleRate);
    std::vector<float> regions[3];
    for (int n = 0; n < 48000; ++n)
    {
        const auto b = splitter.process (std::sin (2.0 * pi * c.frequency * n / sampleRate));
        regions[0].push_back (static_cast<float> (b.low));
        regions[1].push_back (static_cast<float> (b.mid));
        regions[2].push_back (static_cast<float> (b.high));
    }
    for (int r = 0; r < 3; ++r)
    {
        const double a = amplitudeAt (regions[r], 24000, 48000, sampleRate, c.frequency);
        CAPTURE (r, a);
        if (r == c.region)
            CHECK (a > 0.9);
        else
            CHECK (a < 0.1);
    }
}

TEST_CASE ("Detection weights steer the slow stage", "[engine][detection]")
{
    const double sampleRate = 48000.0;
    keel::SlowStage::Settings s;
    s.ceiling = 0.5;
    s.amount = 1.0;

    // Bass-heavy material over the ceiling.
    const auto bassy = twoTone (static_cast<int> (sampleRate * 2), sampleRate, 60.0, 0.9, 2000.0, 0.1);
    const double neutral = steadySlowGainDb (s, bassy);
    s.lowWeight = 0.25;
    const double lowDown = steadySlowGainDb (s, bassy);
    CAPTURE (neutral, lowDown);
    CHECK (neutral < -4.0);
    CHECK (lowDown > neutral + 4.0); // bass no longer rides the mix down

    // Bright material: a higher high weight rides harder.
    s.lowWeight = 1.0;
    const auto bright = twoTone (static_cast<int> (sampleRate * 2), sampleRate, 200.0, 0.2, 9000.0, 0.5);
    const double brightNeutral = steadySlowGainDb (s, bright);
    s.highWeight = 2.0;
    const double brightUp = steadySlowGainDb (s, bright);
    CAPTURE (brightNeutral, brightUp);
    CHECK (brightUp < brightNeutral - 3.0);
}

TEST_CASE ("M/S link decides how much the side signal rides the slow stage", "[engine][detection]")
{
    const double sampleRate = 48000.0;
    const int samples = static_cast<int> (sampleRate);
    auto side = keel::test::makeBuffer (2, samples);
    auto mid = keel::test::makeBuffer (2, samples);
    for (int n = 0; n < samples; ++n)
    {
        const auto v = static_cast<float> (0.9 * std::sin (2.0 * pi * 500.0 * n / sampleRate));
        side[0][static_cast<std::size_t> (n)] = v;
        side[1][static_cast<std::size_t> (n)] = -v;
        mid[0][static_cast<std::size_t> (n)] = v;
        mid[1][static_cast<std::size_t> (n)] = v;
    }

    keel::SlowStage::Settings s;
    s.ceiling = 0.5;
    s.amount = 1.0;
    const double sideLinked = steadySlowGainDb (s, side);
    const double midLinked = steadySlowGainDb (s, mid);
    s.msLink = 0.0;
    const double sideFree = steadySlowGainDb (s, side);
    const double midFree = steadySlowGainDb (s, mid);
    CAPTURE (sideLinked, midLinked, sideFree, midFree);

    CHECK (sideLinked < -4.0);
    CHECK (sideFree == 0.0);                       // side alone no longer counts
    CHECK (std::abs (midFree - midLinked) < 1.0e-6); // mid alone is untouched by it
}

TEST_CASE ("M/S detection at full link matches plain peak detection", "[engine][detection]")
{
    // max(|L|, |R|) is exactly |M| + |S| in double, for any two floats ...
    std::mt19937 random (9);
    std::uniform_real_distribution<float> any (-30.0f, 30.0f);
    for (int n = 0; n < 100000; ++n)
    {
        const double l = any (random), r = any (random);
        CHECK (std::abs (0.5 * (l + r)) + std::abs (0.5 * (l - r)) == std::max (std::abs (l), std::abs (r)));
    }

    // ... so the M/S path barely off full link sounds the same as the plain one.
    keel::SlowStage plain, viaMs;
    plain.prepare (44100.0);
    viaMs.prepare (44100.0);
    keel::SlowStage::Settings s;
    s.ceiling = 0.7;
    s.amount = 0.8;
    plain.setSettings (s);
    s.msLink = 1.0 - 1.0e-12;
    viaMs.setSettings (s);

    const auto input = keel::test::makeTorture (2, 30000, 44100.0, random);
    auto a = input, b = input;
    float* pa[] = { a[0].data(), a[1].data() };
    float* pb[] = { b[0].data(), b[1].data() };
    plain.process (pa, 2, 30000);
    viaMs.process (pb, 2, 30000);
    double worst = 0.0;
    for (std::size_t ch = 0; ch < 2; ++ch)
        for (std::size_t n = 0; n < a[ch].size(); ++n)
            worst = std::max (worst, static_cast<double> (std::abs (a[ch][n] - b[ch][n])));
    CHECK (worst < 1.0e-5);
}

TEST_CASE ("Below the ceiling, no detection setting colours the sound", "[engine][detection]")
{
    // The milestone's test: the crossovers live in the sidechain only, so with
    // no gain reduction the output nulls against the delayed input in every mode.
    const int oversampling = GENERATE (1, 2, 4, 8, 16, 32);
    const int truePeak = GENERATE (0, 8);
    const double link = GENERATE (0.0, 0.5, 1.0);
    CAPTURE (oversampling, truePeak, link);

    const double sampleRate = 48000.0;
    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    keel::LimiterChain::Settings s;
    s.ceiling = 1.0;
    s.oversampling = oversampling;
    s.truePeak = truePeak > 0;
    s.truePeakFactor = std::max (truePeak, 4);
    s.ride = 1.0;
    s.lowEndHold = 1.0;
    s.stereoLink = link;
    s.lowBandLink = 0.5;
    s.lowWeight = 4.0;
    s.midWeight = 0.0;
    s.highWeight = 2.5;
    s.msLink = 0.3;
    chain.setSettings (s);

    std::mt19937 random (23);
    // -12 dBFS: even +12 dB of detection weight stays under the ceiling.
    const auto input = keel::test::makeBandLimited (2, 30000, sampleRate, 18000.0, 0.25, random);
    auto output = input;
    keel::test::runInBlocks (chain, output, random, 512);

    const auto latency = static_cast<std::size_t> (chain.getLatencySamples());
    double worst = 0.0;
    for (std::size_t ch = 0; ch < 2; ++ch)
        for (std::size_t n = 4000; n < input[ch].size(); ++n)
            worst = std::max (worst, std::abs (static_cast<double> (output[ch][n]) - input[ch][n - latency]));
    CAPTURE (20.0 * std::log10 (worst + 1.0e-30));
    CHECK (worst < 1.0e-6); // below -120 dBFS
}

TEST_CASE ("Under reduction, the gain stays wideband: no crossover tilt", "[engine][detection]")
{
    // Heavy weighting on a steady two-tone: both tones come out reduced by the
    // same amount, so the balance between them is exactly what went in.
    const double sampleRate = 48000.0;
    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    keel::LimiterChain::Settings s;
    s.ceiling = 0.5;
    s.ride = 1.0;
    s.rideReleaseSeconds = 1.0;
    s.releaseSeconds = 0.5;
    s.lowWeight = 0.25;
    s.highWeight = 3.0;
    s.msLink = 0.5;
    chain.setSettings (s);

    const int samples = static_cast<int> (sampleRate * 4);
    const auto input = twoTone (samples, sampleRate, 75.0, 0.7, 6000.0, 0.3);
    auto output = input;
    std::mt19937 random (4);
    keel::test::runInBlocks (chain, output, random, 512);

    const auto latency = static_cast<std::size_t> (chain.getLatencySamples());
    const std::size_t from = static_cast<std::size_t> (sampleRate * 2) + latency;
    const std::size_t to = from + static_cast<std::size_t> (sampleRate); // whole cycles of both
    const double lowIn = amplitudeAt (input[0], from - latency, to - latency, sampleRate, 75.0);
    const double highIn = amplitudeAt (input[0], from - latency, to - latency, sampleRate, 6000.0);
    const double lowOut = amplitudeAt (output[0], from, to, sampleRate, 75.0);
    const double highOut = amplitudeAt (output[0], from, to, sampleRate, 6000.0);

    const double lowChangeDb = 20.0 * std::log10 (lowOut / lowIn);
    const double highChangeDb = 20.0 * std::log10 (highOut / highIn);
    CAPTURE (lowChangeDb, highChangeDb);
    CHECK (lowChangeDb < -0.5);                              // there is real reduction
    CHECK (std::abs (lowChangeDb - highChangeDb) < 0.05);    // and it's the same for both
}

TEST_CASE ("Stereo link: unlinked channels limit on their own", "[engine][link]")
{
    const double sampleRate = 48000.0;
    const int samples = static_cast<int> (sampleRate);
    auto make = [&]
    {
        auto b = keel::test::makeBuffer (2, samples);
        for (int n = 0; n < samples; ++n)
        {
            b[0][static_cast<std::size_t> (n)] = static_cast<float> (1.8 * std::sin (2.0 * pi * 1000.0 * n / sampleRate));
            b[1][static_cast<std::size_t> (n)] = static_cast<float> (0.3 * std::sin (2.0 * pi * 700.0 * n / sampleRate));
        }
        return b;
    };

    auto run = [&] (double link, double lowBandLink)
    {
        keel::PeakLimiter limiter;
        limiter.prepare (sampleRate, 2, 0.005, 0.1);
        keel::PeakLimiter::Settings s;
        s.ceiling = 0.9;
        s.stereoLink = link;
        s.lowBandLink = lowBandLink;
        limiter.setSettings (s);
        auto b = make();
        std::mt19937 random (6);
        keel::test::runInBlocks (limiter, b, random, 256);
        CHECK (keel::test::samplePeak (b) <= 0.9f);
        CHECK (limiter.getSafetyCatches() == 0);
        return std::pair { limiter.getChannelGain (0), limiter.getChannelGain (1) };
    };

    const auto linked = run (1.0, 1.0);
    const auto unlinked = run (0.0, 0.0);
    const auto half = run (0.5, 0.0);
    CAPTURE (linked.first, linked.second, unlinked.first, unlinked.second, half.second);

    CHECK (linked.second == linked.first);   // one gain for both
    CHECK (unlinked.second == 1.0f);         // the quiet channel is left alone
    CHECK (unlinked.first < 0.6f);           // the loud one is still limited
    CHECK (half.second < 0.9f);              // half way: the quiet channel follows part way
    CHECK (half.second > linked.second * 1.2f);
}

TEST_CASE ("Low-band link weighting keeps bass-heavy material linked", "[engine][link]")
{
    const double sampleRate = 48000.0;
    const int samples = static_cast<int> (sampleRate);
    auto run = [&] (double lowBandLink)
    {
        keel::PeakLimiter limiter;
        limiter.prepare (sampleRate, 2, 0.005, 0.1);
        keel::PeakLimiter::Settings s;
        s.ceiling = 0.9;
        s.stereoLink = 0.0;
        s.lowBandLink = lowBandLink;
        s.releaseSeconds = 0.2;
        limiter.setSettings (s);

        auto b = keel::test::makeBuffer (2, samples);
        for (int n = 0; n < samples; ++n)
        {
            b[0][static_cast<std::size_t> (n)] = static_cast<float> (1.8 * std::sin (2.0 * pi * 50.0 * n / sampleRate));
            b[1][static_cast<std::size_t> (n)] = static_cast<float> (0.4 * std::sin (2.0 * pi * 50.0 * n / sampleRate));
        }
        std::mt19937 random (7);
        keel::test::runInBlocks (limiter, b, random, 256);
        CHECK (keel::test::samplePeak (b) <= 0.9f);
        return std::pair { limiter.getChannelGain (1), limiter.getCurrentLink() };
    };

    const auto free = run (0.0);
    const auto weighted = run (1.0);
    CAPTURE (free.first, weighted.first, weighted.second);
    CHECK (free.first == 1.0f);
    CHECK (weighted.second > 0.8);        // bass is nearly all of it, so nearly linked
    CHECK (weighted.first < 0.75f);       // and the quiet channel comes down with the loud one
}

TEST_CASE ("The ceiling holds with any link, changing every block", "[engine][link]")
{
    const int oversampling = GENERATE (1, 4);
    const int truePeak = GENERATE (0, 8);
    CAPTURE (oversampling, truePeak);

    const double sampleRate = 44100.0;
    const double ceiling = 0.89;
    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    keel::LimiterChain::Settings s;
    s.ceiling = ceiling;
    s.oversampling = oversampling;
    s.truePeak = truePeak > 0;
    s.truePeakFactor = std::max (truePeak, 4);
    s.lowEndHold = 1.0;
    s.releaseAdaptivity = 1.0;
    s.ride = 0.5;
    s.lowWeight = 0.3;
    s.msLink = 0.5;

    std::mt19937 random (static_cast<unsigned> (oversampling * 11 + truePeak));
    auto buffer = keel::test::makeTorture (2, 120000, sampleRate, random);
    // Different material per channel, so the link really matters.
    std::uniform_real_distribution<float> scale (0.05f, 1.0f);
    for (std::size_t n = 0; n < buffer[1].size(); n += 3000)
    {
        const float k = scale (random);
        for (std::size_t m = n; m < std::min (n + 3000, buffer[1].size()); ++m)
            buffer[1][m] *= k;
    }
    keel::test::appendSilence (buffer, 4000);

    std::uniform_real_distribution<double> unit (0.0, 1.0);
    std::uniform_int_distribution<int> blockSizes (1, 1024);
    const int total = static_cast<int> (buffer[0].size());
    for (int start = 0; start < total;)
    {
        // Snap to the ends often, so linked/unlinked switching is exercised.
        const double r = unit (random);
        s.stereoLink = r < 0.3 ? 1.0 : (r < 0.5 ? 0.0 : unit (random));
        s.lowBandLink = unit (random);
        chain.setSettings (s);

        const int block = std::min (blockSizes (random), total - start);
        float* pointers[] = { buffer[0].data() + start, buffer[1].data() + start };
        chain.process (pointers, 2, block);
        start += block;
    }

    CHECK (keel::test::samplePeak (buffer) <= static_cast<float> (ceiling));
    CHECK (chain.getSafetyCatches() == 0);
}

TEST_CASE ("M4 features don't allocate while processing", "[engine]")
{
    keel::LimiterChain chain;
    chain.prepare (48000.0, 2, 512, 0.005, 0.1);
    keel::LimiterChain::Settings s;
    s.ceiling = 0.8;
    s.oversampling = 4;
    s.truePeak = true;
    s.ride = 0.6;

    std::mt19937 random (3);
    auto buffer = keel::test::makeTorture (2, 512, 48000.0, random);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };

    keel::test::AllocationCounter counter;
    for (int i = 0; i < 40; ++i)
    {
        s.stereoLink = (i % 3 == 0) ? 1.0 : 0.1 * (i % 10);
        s.lowBandLink = 0.05 * (i % 20);
        s.lowWeight = 0.1 * (i % 7);
        s.highWeight = 1.0 + 0.2 * (i % 5);
        s.msLink = (i % 4 == 0) ? 1.0 : 0.25 * (i % 4);
        chain.setSettings (s);
        chain.process (pointers, 2, 512);
    }
    CHECK (counter.count() == 0);
}
