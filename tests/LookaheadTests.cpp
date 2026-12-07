// The Lookahead control: a shorter look-ahead cuts latency. These check that a
// shortened look-ahead is exactly the limiter prepared at that length (so every
// ceiling argument and test for it carries over), that the full look-ahead is
// exactly how Keel played before, and that latency stays exact.

#include "AllocationCounter.h"
#include "LimiterChain.h"
#include "PeakLimiter.h"
#include "TestSignals.h"
#include "TruePeakInterpolator.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <cstring>
#include <vector>

namespace
{
    using keel::test::Buffer;

    void runPeak (keel::PeakLimiter& limiter, Buffer& buffer, int block)
    {
        const int total = static_cast<int> (buffer[0].size());
        std::vector<float*> pointers (buffer.size());
        for (int start = 0; start < total; start += block)
        {
            const int n = std::min (block, total - start);
            for (std::size_t ch = 0; ch < buffer.size(); ++ch)
                pointers[ch] = buffer[ch].data() + start;
            limiter.process (pointers.data(), static_cast<int> (buffer.size()), n);
        }
    }

    bool identical (const Buffer& a, const Buffer& b)
    {
        if (a.size() != b.size())
            return false;
        for (std::size_t ch = 0; ch < a.size(); ++ch)
            if (a[ch].size() != b[ch].size() || std::memcmp (a[ch].data(), b[ch].data(), a[ch].size() * sizeof (float)) != 0)
                return false;
        return true;
    }

    float truePeakOf (const Buffer& buffer, int factor)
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

    keel::LimiterChain::Settings shipped (int oversampling, int truePeak)
    {
        keel::LimiterChain::Settings s;
        s.ceiling = 0.891;
        s.oversampling = oversampling;
        s.truePeak = truePeak > 0;
        s.truePeakFactor = truePeak > 0 ? truePeak : 8;
        s.lowEndHold = 1.0;
        s.releaseAdaptivity = 0.5;
        return s;
    }

    Buffer processChain (const keel::LimiterChain::Settings& s, Buffer buffer, double sampleRate, double preparedLookahead = 0.005)
    {
        keel::LimiterChain chain;
        chain.prepare (sampleRate, static_cast<int> (buffer.size()), 512, preparedLookahead, 0.1);
        chain.setSettings (s);
        std::mt19937 random (9);
        keel::test::runInBlocks (chain, buffer, random, 512);
        return buffer;
    }
}

TEST_CASE ("PeakLimiter: a shortened look-ahead is exactly the limiter prepared that short", "[engine][lookahead]")
{
    const double sampleRate = GENERATE (44100.0, 96000.0);
    const double lookahead = GENERATE (0.00005, 0.0005, 0.0015, 0.003);
    const double attack = GENERATE (0.0005, 0.0015, 0.005); // longer than the look-ahead too: capped alike
    const double lowEndHold = GENERATE (0.0, 1.0);
    const double stereoLink = GENERATE (1.0, 0.4);
    const bool fine = GENERATE (false, true);
    CAPTURE (sampleRate, lookahead, attack, lowEndHold, stereoLink, fine);

    keel::PeakLimiter::Settings settings { 0.891, attack, 0.002, 0.05, lowEndHold, 0.5, stereoLink, 1.0, fine };

    keel::PeakLimiter direct, shortened;
    direct.prepare (sampleRate, 2, lookahead, 0.1);
    direct.setSettings (settings);
    shortened.prepare (sampleRate, 2, 0.005, 0.1);
    shortened.setSettings (settings);
    shortened.setLookahead (lookahead);
    REQUIRE (shortened.getLatencySamples() == direct.getLatencySamples());

    std::mt19937 random (7);
    auto a = keel::test::makeTorture (2, static_cast<int> (sampleRate * 0.4), sampleRate, random);
    auto b = a;
    runPeak (direct, a, 333);
    runPeak (shortened, b, 333);
    CHECK (identical (a, b));
    CHECK (shortened.getSafetyCatches() == 0);
    CHECK (keel::test::samplePeak (b) <= 0.891f);
}

TEST_CASE ("PeakLimiter: setting the full look-ahead again changes nothing", "[engine][lookahead]")
{
    const double sampleRate = 48000.0;
    keel::PeakLimiter::Settings settings { 0.891, 0.0015, 0.0, 0.05, 1.0, 0.5, 1.0, 1.0, false };
    keel::PeakLimiter untouched, roundTrip;
    untouched.prepare (sampleRate, 2, 0.005, 0.1);
    untouched.setSettings (settings);
    roundTrip.prepare (sampleRate, 2, 0.005, 0.1);
    roundTrip.setSettings (settings);
    roundTrip.setLookahead (0.001);
    roundTrip.setLookahead (0.005);
    roundTrip.setLookahead (1.0); // clamped to what prepare() was given

    std::mt19937 random (8);
    auto a = keel::test::makeTorture (2, 30000, sampleRate, random);
    auto b = a;
    runPeak (untouched, a, 256);
    runPeak (roundTrip, b, 256);
    CHECK (roundTrip.getLatencySamples() == untouched.getLatencySamples());
    CHECK (identical (a, b));
}

TEST_CASE ("LimiterChain: the full look-ahead plays exactly as before", "[engine][lookahead]")
{
    const int oversampling = GENERATE (1, 4, 32);
    const int truePeak = GENERATE (0, 8);
    CAPTURE (oversampling, truePeak);
    const double sampleRate = 44100.0;

    std::mt19937 random (5);
    const auto input = keel::test::makeTorture (2, 40000, sampleRate, random);
    auto before = shipped (oversampling, truePeak);
    const auto reference = processChain (before, input, sampleRate);

    for (double lookahead : { 0.005, 0.0051, 1.0 }) // at or above what prepare() was given
    {
        auto s = before;
        s.lookaheadSeconds = lookahead;
        CAPTURE (lookahead);
        CHECK (identical (processChain (s, input, sampleRate), reference));
    }
}

TEST_CASE ("LimiterChain: a shorter look-ahead reports the latency it has and nulls", "[engine][lookahead]")
{
    const int oversampling = GENERATE (1, 4, 32);
    const int truePeak = GENERATE (0, 8);
    const double lookahead = GENERATE (0.0001, 0.0015, 0.003);
    const double sampleRate = GENERATE (44100.0, 96000.0);
    CAPTURE (oversampling, truePeak, lookahead, sampleRate);

    auto s = shipped (oversampling, truePeak);
    s.ceiling = 1.0;
    s.lookaheadSeconds = lookahead;

    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    chain.setSettings (s);
    const int reported = chain.getLatencySamples();

    auto full = s;
    full.lookaheadSeconds = 0.0;
    const int fullLatency = chain.latencyFor (full);
    CHECK (fullLatency - reported == static_cast<int> (std::lround (0.005 * sampleRate)) - static_cast<int> (std::lround (lookahead * sampleRate)));

    std::mt19937 random (17);
    const auto input = keel::test::makeBandLimited (2, 24000, sampleRate, 18000.0, 0.5, random);
    auto output = input;
    keel::test::runInBlocks (chain, output, random, 512);

    auto errorAt = [&] (int delay)
    {
        double worst = 0.0;
        for (std::size_t ch = 0; ch < 2; ++ch)
            for (std::size_t n = 4000; n < input[ch].size(); ++n)
                worst = std::max (worst, std::abs (static_cast<double> (output[ch][n]) - input[ch][n - static_cast<std::size_t> (delay)]));
        return worst;
    };
    CHECK (errorAt (reported) < 1.0e-6);
    CHECK (errorAt (reported - 1) > 1.0e-3);
    CHECK (errorAt (reported + 1) > 1.0e-3);
}

TEST_CASE ("LimiterChain: a shorter look-ahead never crosses the ceiling", "[engine][lookahead]")
{
    const int oversampling = GENERATE (1, 2, 4, 32);
    const int truePeak = GENERATE (0, 4, 8, 16);
    const double lookahead = GENERATE (0.0001, 0.0005, 0.0015);
    const bool tight = GENERATE (false, true);
    CAPTURE (oversampling, truePeak, lookahead, tight);
    const double sampleRate = 44100.0;

    auto s = shipped (oversampling, truePeak);
    s.lookaheadSeconds = lookahead;
    s.attackSeconds = 0.0015; // longer than some look-aheads: capped
    s.tightTruePeak = tight;
    s.finePeaks = lookahead > 0.001;
    s.clipBalance = lookahead < 0.001 ? 0.5 : 0.0;

    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    chain.setSettings (s);

    std::mt19937 random (static_cast<unsigned> (oversampling * 31 + truePeak + static_cast<int> (lookahead * 1.0e5)));
    auto buffer = keel::test::makeTorture (2, 60000, sampleRate, random);
    keel::test::appendSilence (buffer, 4000);
    keel::test::runInBlocks (chain, buffer, random, 1024);

    CHECK (keel::test::samplePeak (buffer) <= static_cast<float> (s.ceiling));
    CHECK (chain.getSafetyCatches() == 0);
    if (truePeak > 0)
        CHECK (truePeakOf (buffer, 32) <= static_cast<float> (s.ceiling) * (1.0f + 1.0e-5f));
}

TEST_CASE ("LimiterChain: changing the look-ahead mid-stream allocates nothing and holds the ceiling", "[engine][lookahead]")
{
    const double sampleRate = 48000.0;
    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    std::mt19937 random (3);
    auto buffer = keel::test::makeTorture (2, 512 * 24, sampleRate, random); // one block per setting below

    keel::test::AllocationCounter counter;
    int block = 0;
    for (double lookahead : { 0.0, 0.003, 0.0001, 0.0015, 0.0, 0.0005, 0.005, 0.002 })
        for (int os : { 1, 4, 32 })
        {
            auto s = shipped (os, 8);
            s.lookaheadSeconds = lookahead;
            chain.setSettings (s);
            float* pointers[] = { buffer[0].data() + block * 512, buffer[1].data() + block * 512 };
            chain.process (pointers, 2, 512);
            ++block;
        }
    CHECK (counter.count() == 0);
    CHECK (keel::test::samplePeak (buffer) <= 0.891f);
    CHECK (chain.getSafetyCatches() == 0);
}
