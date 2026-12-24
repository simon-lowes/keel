#include "AllocationCounter.h"
#include "ListenStage.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <limits>
#include <numbers>
#include <random>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace
{
    constexpr double rate = 48000.0;
    constexpr int block = 256;

    /** Stands in for the limiter: a pure delay and gain, with a known latency. */
    struct FakeChain
    {
        int latency;
        float gain;
        std::vector<std::vector<float>> lines;
        std::size_t pos = 0;

        FakeChain (int latencySamples, float g, int channels)
            : latency (latencySamples), gain (g),
              lines (static_cast<std::size_t> (channels), std::vector<float> (static_cast<std::size_t> (latencySamples) + 1, 0.0f))
        {
        }

        void process (std::vector<std::vector<float>>& audio)
        {
            const std::size_t size = lines[0].size();
            for (std::size_t i = 0; i < audio[0].size(); ++i)
            {
                for (std::size_t ch = 0; ch < audio.size(); ++ch)
                {
                    lines[ch][pos] = audio[ch][i] * gain;
                    audio[ch][i] = lines[ch][(pos + 1) % size];
                }
                pos = (pos + 1) % size;
            }
        }
    };

    struct Rig
    {
        keel::ListenStage listen;
        FakeChain chain;
        std::vector<std::vector<float>> audio;
        std::vector<float*> pointers;
        double phase = 0.0;

        Rig (int latency, float gain) : chain (latency, gain, 2), audio (2, std::vector<float> (block)), pointers (2)
        {
            listen.prepare (rate, 2, block, 2048);
            for (std::size_t ch = 0; ch < 2; ++ch)
                pointers[ch] = audio[ch].data();
        }

        /** Feeds a sine (or noise) block through; returns the rendered block in `audio`. */
        void step (const keel::ListenStage::Settings& settings, float amplitude, std::mt19937* noise = nullptr)
        {
            std::normal_distribution<float> gauss (0.0f, 1.0f);
            for (int i = 0; i < block; ++i)
            {
                const float v = noise != nullptr ? amplitude * gauss (*noise) : amplitude * static_cast<float> (std::sin (phase));
                phase += 2.0 * std::numbers::pi * 997.0 / rate;
                audio[0][static_cast<std::size_t> (i)] = v;
                audio[1][static_cast<std::size_t> (i)] = noise != nullptr ? amplitude * gauss (*noise) : v;
            }
            listen.captureDry (pointers.data(), 2, block);
            chain.process (audio);
            listen.render (pointers.data(), 2, block, chain.latency, settings);
        }

        /** RMS of the left output over many blocks (whole sine periods don't fit one block). */
        double measure (const keel::ListenStage::Settings& settings, float amplitude, int blocks = 375)
        {
            double sum = 0.0;
            for (int b = 0; b < blocks; ++b)
            {
                step (settings, amplitude);
                for (float s : audio[0])
                    sum += static_cast<double> (s) * s;
            }
            return std::sqrt (sum / (blocks * block));
        }

        void run (const keel::ListenStage::Settings& settings, double seconds, float amplitude)
        {
            for (int i = 0; i < static_cast<int> (seconds * rate / block); ++i)
                step (settings, amplitude);
        }
    };
}

TEST_CASE ("Output mode passes the master through bit for bit", "[listen]")
{
    Rig rig (123, 0.5f);
    std::mt19937 random (3);
    keel::ListenStage::Settings settings;

    for (int b = 0; b < 200; ++b)
    {
        std::normal_distribution<float> gauss (0.0f, 0.3f);
        std::vector<std::vector<float>> expected (2, std::vector<float> (block));
        for (int i = 0; i < block; ++i)
            for (std::size_t ch = 0; ch < 2; ++ch)
                rig.audio[ch][static_cast<std::size_t> (i)] = gauss (random);

        rig.listen.captureDry (rig.pointers.data(), 2, block);
        rig.chain.process (rig.audio);
        expected = rig.audio;
        rig.listen.render (rig.pointers.data(), 2, block, rig.chain.latency, settings);
        REQUIRE (rig.audio == expected);
    }
}

TEST_CASE ("Delta is silent when nothing is limited", "[listen]")
{
    // The chain only delays and applies the input gain: nothing is taken away.
    Rig rig (300, 2.0f);
    keel::ListenStage::Settings settings;
    settings.mode = keel::ListenStage::Mode::delta;
    settings.inputGain = 2.0;

    rig.run (settings, 0.2, 0.25f); // let the switch fade in
    float peak = 0.0f;
    for (int b = 0; b < 100; ++b)
    {
        rig.step (settings, 0.25f);
        for (const auto& channel : rig.audio)
            for (float s : channel)
                peak = std::max (peak, std::abs (s));
    }
    CHECK (20.0 * std::log10 (std::max (peak, 1.0e-30f)) < -120.0);
}

TEST_CASE ("Delta is what the limiter took away", "[listen]")
{
    // Output at half the input: the delta is the other half, in phase with the input.
    Rig rig (64, 0.5f);
    keel::ListenStage::Settings settings;
    settings.mode = keel::ListenStage::Mode::delta;
    rig.run (settings, 0.3, 0.5f);
    CHECK_THAT (rig.measure (settings, 0.5f), WithinAbs (0.5 * 0.5 / std::sqrt (2.0), 1.0e-4));
}

TEST_CASE ("Compare plays the input at the output's loudness", "[listen]")
{
    // The "limiter" makes it 12 dB louder; compare must not sound louder or quieter.
    Rig rig (200, 3.981f);
    keel::ListenStage::Settings settings;
    settings.mode = keel::ListenStage::Mode::compare;
    rig.run (settings, 6.0, 0.05f);

    CHECK_THAT (rig.listen.getMatchGainDb(), WithinAbs (12.0, 0.1));
    // Heard level equals the master's level.
    CHECK_THAT (20.0 * std::log10 (rig.measure (settings, 0.05f) / (0.05 * 3.981 / std::sqrt (2.0))), WithinAbs (0.0, 0.1));
}

TEST_CASE ("Switching listening modes fades rather than clicks", "[listen]")
{
    Rig rig (100, 4.0f);
    keel::ListenStage::Settings output, compare;
    compare.mode = keel::ListenStage::Mode::compare;
    rig.run (output, 4.0, 0.1f); // the match gain settles meanwhile

    // Just after the switch, still almost all master.
    rig.step (compare, 0.1f);
    const float firstSample = rig.audio[0][0];
    CHECK (std::abs (firstSample) <= 0.4f); // the master's amplitude, never a jump past it

    float largest = 0.0f;
    for (int b = 0; b < 40; ++b)
    {
        rig.step (compare, 0.1f);
        for (float s : rig.audio[0])
            largest = std::max (largest, std::abs (s));
    }
    // Matched: never louder than the master's own peak (0.4) by more than a whisker.
    CHECK (largest < 0.41f);
}

TEST_CASE ("Streaming preview turns loud masters down and quiet ones up within the peak", "[listen]")
{
    using LS = keel::ListenStage;
    CHECK_THAT (LS::previewGainFor (-8.0, -1.0, -14.0, -1.0), WithinAbs (-6.0, 1.0e-12));
    CHECK_THAT (LS::previewGainFor (-20.0, -6.0, -14.0, -1.0), WithinAbs (5.0, 1.0e-12));  // peak-limited
    CHECK_THAT (LS::previewGainFor (-20.0, -12.0, -14.0, -1.0), WithinAbs (6.0, 1.0e-12));
    CHECK_THAT (LS::previewGainFor (-20.0, -0.5, -14.0, -1.0), WithinAbs (0.0, 1.0e-12));  // no room
    CHECK_THAT (LS::previewGainFor (-8.0, -0.2, -16.0, -1.0), WithinAbs (-8.0, 1.0e-12));
    CHECK (LS::previewGainFor (-std::numeric_limits<double>::infinity(), -100.0, -14.0, -1.0) == 0.0);

    // In use: a sine at -6 dBFS peak is about -9 LUFS; the preview takes it to -14.
    Rig rig (50, 1.0f);
    LS::Settings settings;
    settings.preview = true;
    rig.run (settings, 8.0, 0.5f);
    const double loudness = rig.listen.getOutputMeter().getIntegrated();
    CHECK_THAT (rig.listen.getPreviewGainDb(), WithinAbs (-14.0 - loudness, 0.1));
    CHECK_THAT (20.0 * std::log10 (rig.measure (settings, 0.5f) / (0.5 / std::sqrt (2.0))), WithinAbs (-14.0 - loudness, 0.05));

    // The meters always show the real master, not what the preview plays.
    CHECK (loudness > -10.0);
}

TEST_CASE ("Listening allocates nothing while running", "[listen][realtime]")
{
    Rig rig (512, 1.5f);
    keel::ListenStage::Settings settings;
    rig.run (settings, 0.1, 0.3f);

    keel::test::AllocationCounter counter;
    for (auto mode : { keel::ListenStage::Mode::compare, keel::ListenStage::Mode::delta, keel::ListenStage::Mode::output })
    {
        settings.mode = mode;
        settings.preview = ! settings.preview;
        rig.run (settings, 0.5, 0.3f);
        rig.listen.resetIntegrated();
    }
    CHECK (counter.count() == 0);
}

TEST_CASE ("ListenStage guards non-positive channel and sample counts without OOB access", "[listen][regression]")
{
    keel::ListenStage listen;
    listen.prepare (rate, 2, block, 512);
    keel::ListenStage::Settings settings;

    std::vector<float> left (block, 0.25f), right (block, -0.25f);
    float* ptrs[] = { left.data(), right.data() };
    const float* cPtrs[] = { left.data(), right.data() };

    // M-1: captureDry with numChannels <= 0 or nullptr or numSamples <= 0 must be a safe no-op.
    listen.captureDry (cPtrs, 0, block);
    listen.captureDry (cPtrs, -2, block);
    listen.captureDry (nullptr, 2, block);
    listen.captureDry (cPtrs, 2, 0);
    listen.captureDry (cPtrs, 2, -16);

    // M-1: render with numSamples <= 0 must not produce negative writePos; nullptr/0 channels must not dereference wet.
    listen.render (ptrs, 2, 0, 64, settings);
    listen.render (ptrs, 2, -32, 64, settings);
    listen.render (nullptr, 0, 32, 64, settings);
    listen.render (ptrs, 0, 32, 64, settings);

    // Follow with normal processing to verify ring buffer state (writePos) remains valid.
    for (int b = 0; b < 8; ++b)
    {
        listen.captureDry (cPtrs, 2, block);
        listen.render (ptrs, 2, block, 64, settings);
    }

    for (float s : left)
        REQUIRE (std::isfinite (s));
    for (float s : right)
        REQUIRE (std::isfinite (s));
}

TEST_CASE ("clearAudio drops what the stage holds and keeps its readings", "[listen]")
{
    constexpr int block = 256, delay = 300;
    keel::ListenStage stage;
    stage.prepare (48000.0, 2, block, 1024);
    keel::ListenStage::Settings settings;
    settings.bypass = true; // what comes out is what the delay holds

    std::vector<float> data (block);
    float* channels[] = { data.data(), data.data() };
    const auto run = [&] (int blocks, float level)
    {
        float loudest = 0.0f;
        for (int b = 0; b < blocks; ++b)
        {
            for (std::size_t i = 0; i < data.size(); ++i)
                data[i] = (i / 24) % 2 == 0 ? level : -level;
            stage.captureDry (channels, 2, block);
            stage.render (channels, 2, block, delay, settings);
            for (float v : data)
                loudest = std::max (loudest, std::abs (v));
        }
        return loudest;
    };

    run (400, 0.5f);
    const double integrated = stage.getOutputMeter().getIntegrated(), peak = stage.getOutputMeter().getTruePeakDb();
    REQUIRE (std::isfinite (integrated));
    REQUIRE (stage.getDistortionMeter().hasOverallReading());

    stage.clearAudio();
    CHECK (stage.getOutputMeter().getIntegrated() == integrated);
    CHECK (stage.getOutputMeter().getTruePeakDb() == peak);
    CHECK (stage.getDistortionMeter().hasOverallReading());
    CHECK (run (10, 0.0f) == 0.0f);
}
