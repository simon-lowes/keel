#include "AllocationCounter.h"
#include "Oversampler.h"
#include "TestSignals.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>

using keel::test::Buffer;

namespace
{
    /** Up then down, block by block, as the limiter uses it. */
    struct RoundTrip
    {
        keel::Oversampler& os;
        void process (float* const* channels, int numChannels, int numSamples)
        {
            os.upsample (channels, numChannels, numSamples);
            os.downsample (channels, numChannels, numSamples);
        }
    };
}

TEST_CASE ("Oversampler round trip is a pure delay in the passband", "[engine]")
{
    const int factor = GENERATE (1, 2, 4, 8, 16, 32);
    const double sampleRate = GENERATE (44100.0, 48000.0);
    CAPTURE (factor, sampleRate);

    keel::Oversampler os;
    os.prepare (2, 512, 32);
    os.setFactor (factor);
    REQUIRE (os.getFactor() == factor);
    REQUIRE (os.getLatencySamples() == os.latencyForFactor (factor));

    std::mt19937 random (42);
    // Up to 19 kHz, peaking at about -1 dBFS.
    const auto input = keel::test::makeBandLimited (2, 30000, sampleRate, 19000.0, 0.89, random);
    auto output = input;
    RoundTrip trip { os };
    keel::test::runInBlocks (trip, output, random, 512);

    const auto latency = static_cast<std::size_t> (os.getLatencySamples());
    double worst = 0.0;
    for (std::size_t ch = 0; ch < 2; ++ch)
        for (std::size_t n = latency + 2000; n < input[ch].size(); ++n)
            worst = std::max (worst, std::abs (static_cast<double> (output[ch][n]) - input[ch][n - latency]));

    // The null is below -120 dBFS.
    CAPTURE (20.0 * std::log10 (worst + 1.0e-30));
    CHECK (worst < 1.0e-6);
}

TEST_CASE ("Oversampler latency is short enough to live with", "[engine]")
{
    keel::Oversampler os;
    os.prepare (1, 64, 32);
    CHECK (os.latencyForFactor (1) == 0);
    for (int f : { 2, 4, 8, 16, 32 })
    {
        CAPTURE (f);
        CHECK (os.latencyForFactor (f) <= 128); // under 3 ms at 44.1 kHz
    }
}

TEST_CASE ("Oversampler downsampling rejects what lies above the base Nyquist", "[engine]")
{
    const int factor = GENERATE (2, 4, 8, 16, 32);
    CAPTURE (factor);
    const double sampleRate = 44100.0;

    keel::Oversampler os;
    os.prepare (1, 256, 32);
    os.setFactor (factor);

    // A full-scale tone at 24.1 kHz and above (the start of the first stage's
    // stopband), written straight into the oversampled buffer.
    const double topRate = sampleRate * factor;
    for (double frequency : { 24100.0, 30000.0, 0.45 * topRate })
    {
        CAPTURE (frequency);
        os.reset();
        std::vector<float> base (256, 0.0f);
        float* pointers[] = { base.data() };
        double worst = 0.0;
        long topIndex = 0;

        for (int block = 0; block < 40; ++block)
        {
            auto* const* up = os.upsample (pointers, 1, 256);
            for (int i = 0; i < 256 * factor; ++i, ++topIndex)
                up[0][i] = static_cast<float> (std::sin (2.0 * std::numbers::pi * frequency * static_cast<double> (topIndex) / topRate));
            os.downsample (pointers, 1, 256);
            if (block > 4)
                for (float s : base)
                    worst = std::max (worst, static_cast<double> (std::abs (s)));
            std::fill (base.begin(), base.end(), 0.0f);
        }

        CAPTURE (20.0 * std::log10 (worst + 1.0e-30));
        CHECK (worst < 1.0e-6); // at least 120 dB down
    }
}

TEST_CASE ("Oversampler doesn't allocate while processing or switching", "[engine]")
{
    keel::Oversampler os;
    os.prepare (2, 512, 32);

    auto buffer = keel::test::makeBuffer (2, 512);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };

    keel::test::AllocationCounter counter;
    for (int f : { 1, 2, 4, 8, 16, 32 })
    {
        os.setFactor (f);
        os.upsample (pointers, 2, 512);
        os.downsample (pointers, 2, 512);
    }
    CHECK (counter.count() == 0);
}

TEST_CASE ("Oversampler factors up to 16 are bit-identical whether prepared for 16 or 32", "[engine]")
{
    // 32x arrived later as one more stage on the end; it must leave every
    // earlier factor sounding exactly as it did.
    const int factor = GENERATE (1, 2, 4, 8, 16);
    CAPTURE (factor);

    keel::Oversampler before, after;
    before.prepare (2, 512, 16);
    after.prepare (2, 512, 32);
    before.setFactor (factor);
    after.setFactor (factor);
    REQUIRE (before.getLatencySamples() == after.getLatencySamples());

    std::mt19937 random (7);
    const auto input = keel::test::makeTorture (2, 20000, 44100.0, random);
    auto a = input;
    auto b = input;
    std::mt19937 blocksA (11), blocksB (11);
    RoundTrip tripA { before }, tripB { after };
    keel::test::runInBlocks (tripA, a, blocksA, 512);
    keel::test::runInBlocks (tripB, b, blocksB, 512);
    CHECK (a == b);
}

TEST_CASE ("Oversampler output doesn't depend on how the audio is split into blocks", "[engine]")
{
    // Each stage computes four outputs side by side and the rest one at a time;
    // both must give the same bits, and the history carried between blocks must
    // join seamlessly, however the blocks fall.
    const int factor = GENERATE (2, 4, 8, 16, 32);
    CAPTURE (factor);

    std::mt19937 random (5);
    const auto input = keel::test::makeTorture (2, 6000, 44100.0, random);

    auto runWith = [&] (int maxBlock, bool fixed)
    {
        keel::Oversampler os;
        os.prepare (2, maxBlock, 32);
        os.setFactor (factor);
        auto buffer = input;
        RoundTrip trip { os };
        if (fixed)
        {
            for (std::size_t start = 0; start < buffer[0].size(); start += static_cast<std::size_t> (maxBlock))
            {
                const int n = static_cast<int> (std::min<std::size_t> (static_cast<std::size_t> (maxBlock), buffer[0].size() - start));
                float* p[] = { buffer[0].data() + start, buffer[1].data() + start };
                trip.process (p, 2, n);
            }
        }
        else
        {
            std::mt19937 blocks (13);
            keel::test::runInBlocks (trip, buffer, blocks, maxBlock);
        }
        return buffer;
    };

    const auto oneAtATime = runWith (1, true);
    CHECK (runWith (3, true) == oneAtATime);
    CHECK (runWith (4, true) == oneAtATime);
    CHECK (runWith (512, true) == oneAtATime);
    CHECK (runWith (512, false) == oneAtATime);
}
