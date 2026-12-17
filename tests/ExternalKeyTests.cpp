#include "AllocationCounter.h"
#include "LimiterChain.h"
#include "Measurements.h"
#include "QualityMeasures.h"
#include "TestSignals.h"
#include "TruePeakInterpolator.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <cstring>

namespace
{
    using keel::test::Buffer;

    keel::LimiterChain::Settings keySettings (int oversampling, bool truePeak, double ceiling)
    {
        keel::LimiterChain::Settings s;
        s.ceiling = ceiling;
        s.oversampling = oversampling;
        s.truePeak = truePeak;
        s.lowEndHold = 1.0;
        return s;
    }

    /** Runs the chain over audio in random blocks, the key alongside (nullptr: no key). */
    void runKeyed (keel::LimiterChain& chain, Buffer& audio, const Buffer* key, std::mt19937& random, int maxBlock = 1024)
    {
        std::uniform_int_distribution<int> blockSizes (1, maxBlock);
        const int total = static_cast<int> (audio[0].size());
        std::vector<float*> pointers (audio.size());
        std::vector<const float*> keyPointers (key != nullptr ? key->size() : 0);

        for (int start = 0; start < total;)
        {
            const int block = std::min (blockSizes (random), total - start);
            for (std::size_t ch = 0; ch < audio.size(); ++ch)
                pointers[ch] = audio[ch].data() + start;
            if (key != nullptr)
            {
                for (std::size_t ch = 0; ch < key->size(); ++ch)
                    keyPointers[ch] = (*key)[ch].data() + start;
                chain.process (pointers.data(), static_cast<int> (audio.size()), block, keyPointers.data(), static_cast<int> (key->size()));
            }
            else
            {
                chain.process (pointers.data(), static_cast<int> (audio.size()), block);
            }
            start += block;
        }
    }

    bool identical (const Buffer& a, const Buffer& b)
    {
        for (std::size_t ch = 0; ch < a.size(); ++ch)
            if (std::memcmp (a[ch].data(), b[ch].data(), a[ch].size() * sizeof (float)) != 0)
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
}

TEST_CASE ("External key: no key, or a silent one, changes nothing", "[engine][key]")
{
    const int oversampling = GENERATE (1, 4, 32);
    const bool truePeak = GENERATE (false, true);
    CAPTURE (oversampling, truePeak);

    std::mt19937 source (5);
    const auto input = keel::test::makeTorture (2, 30000, 44100.0, source);

    auto settings = keySettings (oversampling, truePeak, 0.89);
    settings.ride = 0.4;
    settings.clipBalance = 0.3;

    Buffer plain = input, nullKey = input, silentKey = input;
    {
        keel::LimiterChain chain;
        chain.prepare (44100.0, 2, 512, 0.005, 0.1);
        chain.setSettings (settings);
        std::mt19937 blocks (9);
        runKeyed (chain, plain, nullptr, blocks);
    }
    {
        keel::LimiterChain chain;
        chain.prepare (44100.0, 2, 512, 0.005, 0.1);
        chain.setSettings (settings);
        std::mt19937 blocks (9);
        std::vector<float*> pointers { nullKey[0].data(), nullKey[1].data() };
        // A null key pointer is the same call as no key.
        int start = 0;
        std::uniform_int_distribution<int> sizes (1, 1024);
        while (start < 30000)
        {
            const int block = std::min (sizes (blocks), 30000 - start);
            float* p[] = { nullKey[0].data() + start, nullKey[1].data() + start };
            chain.process (p, 2, block, nullptr, 2);
            start += block;
        }
    }
    {
        keel::LimiterChain chain;
        chain.prepare (44100.0, 2, 512, 0.005, 0.1);
        chain.setSettings (settings);
        const auto silence = keel::test::makeBuffer (2, 30000);
        std::mt19937 blocks (9);
        runKeyed (chain, silentKey, &silence, blocks);
    }

    CHECK (identical (plain, nullKey));
    CHECK (identical (plain, silentKey));
}

TEST_CASE ("External key: the audio itself as key changes nothing (without the clipper)", "[engine][key]")
{
    // The key is turned down with the audio by the ride and goes through its own
    // copy of the same oversampling filters, so it asks the fast stage for
    // exactly the gain the audio does.
    const int oversampling = GENERATE (1, 2, 4, 8, 16, 32);
    const bool truePeak = GENERATE (false, true);
    const double ride = GENERATE (0.0, 0.4);
    const bool keyLowEnd = GENERATE (false, true); // the key's bass is then the audio's
    CAPTURE (oversampling, truePeak, ride, keyLowEnd);

    std::mt19937 source (11);
    const auto input = keel::test::makeTorture (2, 30000, 48000.0, source);
    auto settings = keySettings (oversampling, truePeak, 0.89);
    settings.ride = ride;
    settings.keyLowEnd = keyLowEnd;

    Buffer plain = input, keyed = input;
    for (auto* buffer : { &plain, &keyed })
    {
        keel::LimiterChain chain;
        chain.prepare (48000.0, 2, 512, 0.005, 0.1);
        chain.setSettings (settings);
        std::mt19937 blocks (21);
        runKeyed (chain, *buffer, buffer == &keyed ? &input : nullptr, blocks);
    }
    CHECK (identical (plain, keyed));
}

TEST_CASE ("External key: a loud key turns quiet audio down by what the key needs", "[engine][key]")
{
    const int oversampling = GENERATE (1, 4, 16);
    const double ride = GENERATE (0.0, 0.5);
    CAPTURE (oversampling, ride);
    const double sampleRate = 44100.0, ceiling = std::pow (10.0, -1.0 / 20.0);
    const int length = 44100;

    // Audio a 1 kHz tone at -20 dBFS, never near the ceiling; key a 100 Hz tone
    // peaking at -1 + 6 = +5 dBFS (with key gain 0 dB), so the key needs 6 dB.
    const auto audio = keel::test::makeSine (2, length, sampleRate, 1000.0, 0.1);
    const auto key = keel::test::makeSine (1, length, sampleRate, 100.0, ceiling * 2.0);

    auto settings = keySettings (oversampling, false, ceiling);
    settings.ride = ride;
    Buffer output = audio;
    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    chain.setSettings (settings);
    std::mt19937 blocks (3);
    runKeyed (chain, output, &key, blocks);

    // Once settled, the tone comes out 6 dB down (low-end hold keeps the gain
    // flat across the key's cycle, so the tone isn't modulated by it).
    const int latency = chain.getLatencySamples();
    float peakOut = 0.0f;
    for (int n = length / 2; n < length; ++n)
        peakOut = std::max (peakOut, std::abs (output[0][static_cast<std::size_t> (n)]));
    const double gainDb = 20.0 * std::log10 (peakOut / 0.1);
    CAPTURE (gainDb, latency);
    CHECK (std::abs (gainDb + 6.0206) < 0.1);

    // Key Gain scales it: -6 dB puts the key right at the ceiling, so nothing happens.
    settings.keyGain = 0.5;
    Buffer quiet = audio;
    keel::LimiterChain other;
    other.prepare (sampleRate, 2, 512, 0.005, 0.1);
    other.setSettings (settings);
    runKeyed (other, quiet, &key, blocks);
    float quietPeak = 0.0f;
    for (int n = length / 2; n < length; ++n)
        quietPeak = std::max (quietPeak, std::abs (quiet[0][static_cast<std::size_t> (n)]));
    CHECK (std::abs (20.0 * std::log10 (quietPeak / 0.1)) < 0.01);
}

TEST_CASE ("External key: the gain comes down before the key's hit, like the audio's own", "[engine][key]")
{
    const int oversampling = GENERATE (1, 4, 32);
    CAPTURE (oversampling);
    const double sampleRate = 48000.0;
    const int length = 20000, hit = 10000;

    // Steady audio at -12 dBFS; a key that's silent apart from five cycles of
    // 1 kHz peaking at +6 dBFS.
    auto audio = keel::test::makeBuffer (2, length);
    for (auto& channel : audio)
        std::fill (channel.begin(), channel.end(), 0.25f);
    auto key = keel::test::makeBuffer (1, length);
    for (int n = hit; n < hit + 240; ++n)
        key[0][static_cast<std::size_t> (n)] = static_cast<float> (2.0 * std::sin (2.0 * 3.141592653589793 * 1000.0 * (n - hit) / sampleRate));

    auto settings = keySettings (oversampling, false, 1.0);
    settings.lowEndHold = 0.0;
    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    chain.setSettings (settings);
    std::mt19937 blocks (8);
    Buffer output = audio;
    runKeyed (chain, output, &key, blocks);

    // In output time the hit lands at hit + latency; the gain is already fully
    // down there (6 dB) and was still at unity well before the look-ahead began.
    const int latency = chain.getLatencySamples();
    const auto at = [&] (int n) { return output[0][static_cast<std::size_t> (n)]; };
    CHECK (std::abs (at (hit + latency + 12) - 0.125f) < 2.0e-3f);
    CHECK (std::abs (at (hit + latency + 120) - 0.125f) < 2.0e-3f);
    CHECK (std::abs (at (hit + latency - 400) - 0.25f) < 1.0e-5f);
    CHECK (at (hit + latency - 120) < 0.25f); // the attack starts ahead of the hit
}

TEST_CASE ("External key never lets the audio past the ceiling", "[engine][key]")
{
    const int oversampling = GENERATE (1, 2, 4, 16, 32);
    const int truePeak = GENERATE (0, 8, 16);
    const bool tight = GENERATE (false, true);
    const bool keyLowEnd = GENERATE (false, true);
    CAPTURE (oversampling, truePeak, tight, keyLowEnd);
    const double sampleRate = 44100.0, ceiling = 0.89;

    auto settings = keySettings (oversampling, truePeak > 0, ceiling);
    settings.truePeakFactor = std::max (truePeak, 8);
    settings.tightTruePeak = tight;
    settings.keyLowEnd = keyLowEnd;
    settings.ride = 0.3;
    settings.clipBalance = 0.4;
    settings.keyGain = 0.7;

    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    chain.setSettings (settings);

    std::mt19937 random (static_cast<unsigned> (oversampling * 13 + truePeak + (tight ? 7 : 0)));
    auto buffer = keel::test::makeTorture (2, 80000, sampleRate, random);
    auto key = keel::test::makeTorture (2, 80000, sampleRate, random);
    keel::test::appendSilence (buffer, 4000);
    keel::test::appendSilence (key, 4000);
    runKeyed (chain, buffer, &key, random);

    CHECK (keel::test::samplePeak (buffer) <= static_cast<float> (ceiling));
    CHECK (chain.getSafetyCatches() == 0);
    if (truePeak > 0)
        CHECK (truePeakOf (buffer, 32) <= static_cast<float> (ceiling) * (1.0f + 1.0e-5f));
}

TEST_CASE ("External key: mono key on stereo audio, keys that come and go, no allocation", "[engine][key]")
{
    keel::LimiterChain chain;
    chain.prepare (48000.0, 2, 512, 0.005, 0.1);
    std::mt19937 random (4);
    auto buffer = keel::test::makeTorture (2, 512, 48000.0, random);
    auto key = keel::test::makeTorture (1, 512, 48000.0, random);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };
    const float* keyPointers[] = { key[0].data(), key[0].data(), key[0].data() };

    keel::test::AllocationCounter counter;
    for (int os : { 1, 2, 4, 8, 16, 32 })
        for (int keyChannels : { 0, 1, 2, 3 })
            for (bool keyLowEnd : { false, true })
            {
                auto settings = keySettings (os, os > 4, 0.9);
                settings.keyLowEnd = keyLowEnd;
                chain.setSettings (settings);
                chain.process (pointers, 2, 512, keyPointers, keyChannels);
                CHECK (keel::test::samplePeak (buffer) <= 0.9f);
            }
    CHECK (counter.count() == 0);
    CHECK (chain.getSafetyCatches() == 0);
}

TEST_CASE ("Key Low End: with no key it changes nothing", "[engine][key]")
{
    const int oversampling = GENERATE (1, 4, 32);
    CAPTURE (oversampling);
    std::mt19937 source (17);
    const auto input = keel::test::makeTorture (2, 30000, 44100.0, source);
    auto settings = keySettings (oversampling, true, 0.89);
    settings.ride = 0.4;
    settings.clipBalance = 0.3;
    settings.stereoLink = 0.5; // the low-band link reads the bass too

    Buffer off = input, on = input;
    for (auto* buffer : { &off, &on })
    {
        settings.keyLowEnd = buffer == &on;
        keel::LimiterChain chain;
        chain.prepare (44100.0, 2, 512, 0.005, 0.1);
        chain.setSettings (settings);
        std::mt19937 blocks (9);
        runKeyed (chain, *buffer, nullptr, blocks);
    }
    CHECK (identical (off, on));
}

TEST_CASE ("Key Low End: two instances keyed by the same sum hold alike", "[engine][key]")
{
    // A drum loop (kick bass) and a stem with no bass, keyed by their sum: each
    // instance's low-end hold timed from its own audio makes their gains differ;
    // timed from the shared key, they hold alike. What's left is each stem's own
    // peaks where the two partly cancel in the sum (hundredths of a dB here).
    const int oversampling = GENERATE (1, 4);
    CAPTURE (oversampling);
    const double rate = 48000.0;
    const int length = static_cast<int> (rate * 3.0);
    auto drums = keel::test::makeDrumLoop (2, length, rate);
    std::mt19937 random (29);
    auto music = keel::test::makeBandLimited (2, length, rate, 16000.0, 0.6, random);
    auto sum = drums;
    for (std::size_t ch = 0; ch < 2; ++ch)
        for (std::size_t n = 0; n < sum[ch].size(); ++n)
            sum[ch][n] += music[ch][n];
    const double drive = 2.0 / keel::test::samplePeak (sum);
    for (auto* b : { &drums, &music, &sum })
        for (auto& channel : *b)
            for (auto& v : channel)
                v = static_cast<float> (v * drive);

    auto worstMismatch = [&] (bool keyLowEnd)
    {
        auto settings = keySettings (oversampling, false, 1.0);
        settings.keyLowEnd = keyLowEnd;
        std::vector<float> gains[2];
        int i = 0;
        for (const auto* stem : { &drums, &music })
        {
            keel::LimiterChain chain;
            chain.prepare (rate, 2, 512, 0.005, 0.1);
            chain.setSettings (settings);
            Buffer audio = *stem;
            for (int n = 0; n < length; n += 64)
            {
                float* p[] = { audio[0].data() + n, audio[1].data() + n };
                const float* k[] = { sum[0].data() + n, sum[1].data() + n };
                chain.process (p, 2, 64, k, 2);
                gains[i].push_back (chain.getCurrentGain());
            }
            CHECK (keel::test::samplePeak (audio) <= 1.0f);
            ++i;
        }
        double worst = 0.0;
        for (std::size_t n = 0; n < gains[0].size(); ++n)
            worst = std::max (worst, std::abs (20.0 * std::log10 (gains[0][n] / gains[1][n])));
        return worst;
    };

    const double off = worstMismatch (false), on = worstMismatch (true);
    CAPTURE (off, on);
    CHECK (off > 0.3);
    CHECK (on < 0.05);
}
