#include "AllocationCounter.h"
#include "CodecPreview.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <numbers>
#include <random>
#include <thread>
#include <vector>

using keel::CodecChoice;
using keel::CodecPreview;
using keel::CodecStream;
using keel::Resampler;

namespace
{
    /** Noise with a falling spectrum under a few notes: enough for a codec to work on. */
    std::vector<float> music (double rate, double seconds, unsigned seed = 1)
    {
        std::mt19937 random (seed);
        std::normal_distribution<double> noise (0.0, 1.0);
        std::vector<float> audio (static_cast<std::size_t> (rate * seconds));
        double low = 0.0;
        const double keep = std::exp (-2.0 * std::numbers::pi * 600.0 / rate);
        for (std::size_t i = 0; i < audio.size(); ++i)
        {
            low = keep * low + (1.0 - keep) * noise (random);
            const double t = static_cast<double> (i) / rate;
            double notes = 0.0;
            for (double hz : { 110.0, 277.2, 659.3, 1480.0 })
                notes += std::sin (2.0 * std::numbers::pi * hz * t) * (0.6 + 0.4 * std::sin (2.0 * std::numbers::pi * 1.7 * t));
            audio[i] = static_cast<float> (0.08 * notes + 0.6 * low);
        }
        return audio;
    }

    /** Signal over difference, in dB, with b read `shift` samples late. */
    double match (const std::vector<float>& a, const std::vector<float>& b, std::size_t from, std::size_t to, int shift = 0)
    {
        double signal = 0.0, difference = 0.0;
        for (std::size_t i = from; i < to; ++i)
        {
            const double d = static_cast<double> (a[i]) - b[static_cast<std::size_t> (static_cast<std::ptrdiff_t> (i) + shift)];
            signal += static_cast<double> (a[i]) * a[i];
            difference += d * d;
        }
        return 10.0 * std::log10 (signal / std::max (difference, 1.0e-30));
    }

    /** Runs a preview as a host would, waiting for its thread instead of the clock. */
    struct Player
    {
        CodecPreview& preview;
        int block;
        std::int64_t position = 0;

        std::vector<float> play (const std::vector<float>& audio, bool feed = true, bool hear = true)
        {
            std::vector<float> heard;
            std::vector<float> right (static_cast<std::size_t> (block));
            for (std::size_t at = 0; at + static_cast<std::size_t> (block) <= audio.size(); at += static_cast<std::size_t> (block))
            {
                for (std::size_t i = 0; i < right.size(); ++i)
                    right[i] = 0.5f * audio[at + i];
                const float* master[] = { audio.data() + at, right.data() };
                const bool changed = preview.process (master, 2, block, feed, hear);
                const float* from = changed ? preview.heard()[0] : master[0];
                heard.insert (heard.end(), from, from + block);
                position += block;
                if (feed)
                    waitFor (position + block - preview.getDelaySamples() + block);
            }
            return heard;
        }

        void waitFor (std::int64_t wanted) const
        {
            const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds (20);
            while (preview.getDecodedPosition() < wanted && std::chrono::steady_clock::now() < giveUp)
                std::this_thread::sleep_for (std::chrono::microseconds (200));
        }
    };
}

TEST_CASE ("The resampler is exact in time and transparent in the audible band, there and back", "[codec]")
{
    for (double rate : { 44100.0, 88200.0, 96000.0, 192000.0, 48000.0, 44056.0 })
    {
        INFO (rate << " Hz");
        Resampler up (rate, 48000.0), down (48000.0, rate);
        std::vector<float> in (static_cast<std::size_t> (rate));
        for (std::size_t i = 0; i < in.size(); ++i)
            for (double hz : { 50.0, 997.0, 9000.0, 18500.0 })
                in[i] += static_cast<float> (0.2 * std::sin (2.0 * std::numbers::pi * hz * static_cast<double> (i) / rate));

        Resampler::Stereo middle, out;
        for (std::size_t at = 0; at < in.size(); at += 500) // in odd pieces
        {
            const auto n = std::min<std::size_t> (500, in.size() - at);
            up.process (in.data() + at, in.data() + at, n, middle);
            down.process (middle[0].data(), middle[1].data(), middle[0].size(), out);
            middle[0].clear();
            middle[1].clear();
        }
        REQUIRE (out[0].size() > in.size() * 98 / 100);
        CHECK (match (in, out[0], 4000, out[0].size() - 10) > 85.0);
        CHECK (out[0] == out[1]);
    }
}

TEST_CASE ("Every codec gives the master back in time, at its bitrate, well within the preview's delay", "[codec]")
{
    for (double rate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto left = music (rate, 6.0), right = music (rate, 6.0, 2);
        for (std::size_t choice = 1; choice < keel::codecChoices.size(); ++choice)
        {
            INFO (keel::codecChoices[choice].name << " at " << rate << " Hz");
            CodecStream stream (keel::codecChoices[choice], rate);
            REQUIRE (stream.isValid());

            Resampler::Stereo out;
            std::size_t longestWait = 0;
            const std::size_t piece = 128;
            for (std::size_t at = 0; at + piece <= left.size(); at += piece)
            {
                stream.push (left.data() + at, right.data() + at, piece, out);
                longestWait = std::max (longestWait, at + piece - std::min (at + piece, out[0].size()));
            }
            CHECK (static_cast<double> (longestWait) / rate < 0.6 * CodecPreview::delaySeconds);

            const auto from = static_cast<std::size_t> (rate), to = out[0].size() - 100;
            const double aligned = match (left, out[0], from, to);
            CHECK (aligned > 9.0);
            CHECK (match (right, out[1], from, to) > 9.0);
            CHECK (aligned > match (left, out[0], from, to, 1)); // not a sample either way
            CHECK (aligned > match (left, out[0], from, to, -1));

            const double kbps = 8.0 * static_cast<double> (stream.getEncodedBytes()) / 6.0 / 1000.0;
            INFO (kbps << " kbit/s, " << aligned << " dB, waits " << static_cast<double> (longestWait) / rate << " s");
            CHECK (kbps > 0.4 * keel::codecChoices[choice].kbps); // variable rate: simple music takes less
            CHECK (kbps < 1.3 * keel::codecChoices[choice].kbps);
        }
    }
}

TEST_CASE ("Peaks over full scale survive decoding, to be measured", "[codec]")
{
    const auto quiet = music (48000.0, 2.0);
    std::vector<float> loud (quiet.size());
    for (std::size_t i = 0; i < loud.size(); ++i)
        loud[i] = std::clamp (12.0f * quiet[i], -1.0f, 1.0f); // hard clipped: a codec overshoots this
    for (std::size_t choice : { std::size_t { 2 }, std::size_t { 5 } })
    {
        INFO (keel::codecChoices[choice].name);
        CodecStream stream (keel::codecChoices[choice], 48000.0);
        Resampler::Stereo out;
        stream.push (loud.data(), loud.data(), loud.size(), out);
        CHECK (stream.getTruePeak() > 1.05f);
        stream.resetPeak();
        CHECK (stream.getTruePeak() == 0.0f);
    }
}

TEST_CASE ("The preview plays the decoded master a fixed time late, with no gaps", "[codec][thread]")
{
    constexpr double rate = 44100.0;
    const auto audio = music (rate, 3.0);
    for (int block : { 64, 1024 })
        for (int choice : { 2, 5 })
        {
            INFO (keel::codecChoices[static_cast<std::size_t> (choice)].name << ", blocks of " << block);
            CodecPreview preview;
            preview.prepare (rate, block);
            preview.setCodec (choice);
            Player player { preview, block };
            const auto heard = player.play (audio);
            CHECK (preview.getMissedSamples() == 0);
            CHECK (preview.getTruePeak() > 0.1f);

            const auto delay = static_cast<std::size_t> (preview.getDelaySamples());
            // Until there's something old enough, the master itself.
            CHECK (std::equal (heard.begin(), heard.begin() + static_cast<std::ptrdiff_t> (delay - static_cast<std::size_t> (block)), audio.begin()));
            const std::vector<float> late (heard.begin() + static_cast<std::ptrdiff_t> (delay), heard.end());
            const double similarity = match (audio, late, 22050, late.size() - 100);
            CHECK (similarity > 9.0);
            CHECK (similarity < 60.0); // really the codec's work
        }
}

TEST_CASE ("Off, or in a bounce, the preview passes nothing on, straight away", "[codec][thread]")
{
    const auto audio = music (48000.0, 1.0);
    CodecPreview preview;
    preview.prepare (48000.0, 256);
    Player player { preview, 256 };

    const float* master[] = { audio.data(), audio.data() };
    CHECK_FALSE (preview.process (master, 2, 256, true, true));

    preview.setCodec (2);
    player.position = 0;
    player.play (audio);
    CHECK (preview.process (master, 2, 256, true, true));
    CHECK_FALSE (preview.process (master, 2, 256, false, true)); // no fade: the bounce is the master

    // Switched off while playing: fades within 10 ms or so, then nothing.
    player.play (audio);
    REQUIRE (preview.process (master, 2, 256, true, true));
    preview.setCodec (0);
    CHECK (preview.process (master, 2, 256, true, true));
    preview.process (master, 2, 256, true, true);
    CHECK_FALSE (preview.process (master, 2, 256, true, true));
    CHECK (preview.getTruePeak() == 0.0f);
}

TEST_CASE ("A late thread leaves the master playing, not a hole", "[codec][thread]")
{
    // Faster than any thread could follow: nothing waits here.
    const auto audio = music (48000.0, 4.0);
    CodecPreview preview;
    preview.prepare (48000.0, 512);
    preview.setCodec (6);
    std::vector<float> heard;
    for (std::size_t at = 0; at + 512 <= audio.size(); at += 512)
    {
        const float* master[] = { audio.data() + at, audio.data() + at };
        const bool changed = preview.process (master, 2, 512, true, true);
        const float* from = changed ? preview.heard()[0] : master[0];
        heard.insert (heard.end(), from, from + 512);
    }
    CHECK (preview.getMissedSamples() > 0);
    const auto delay = static_cast<std::size_t> (preview.getDelaySamples());
    const std::vector<float> late (heard.begin() + static_cast<std::ptrdiff_t> (delay), heard.end());
    CHECK (match (audio, late, 4800, late.size() - 100) > 9.0);
}

TEST_CASE ("A reset drops the audio inside the preview", "[codec][thread]")
{
    CodecPreview preview;
    preview.prepare (48000.0, 256);
    preview.setCodec (2);
    Player player { preview, 256 };
    player.play (music (48000.0, 1.0));
    preview.reset();
    float loudest = 0.0f;
    for (float v : player.play (std::vector<float> (48000, 0.0f)))
        loudest = std::max (loudest, std::abs (v));
    CHECK (loudest < 1.0e-4f);
}

TEST_CASE ("Codecs can be changed, and the preview prepared again, while audio plays", "[codec][thread]")
{
    const auto audio = music (48000.0, 1.0);
    CodecPreview preview;
    preview.prepare (48000.0, 128);
    std::atomic<bool> done { false };
    std::thread player ([&]
    {
        const float* master[] = { nullptr, nullptr };
        for (std::size_t at = 0; ! done; at = (at + 128) % (audio.size() - 128))
        {
            master[0] = master[1] = audio.data() + at;
            preview.process (master, 2, 128, true, true);
            if (at % 12800 == 0)
                preview.reset();
            std::this_thread::sleep_for (std::chrono::microseconds (100));
        }
    });
    for (int i = 0; i < 30; ++i)
    {
        preview.setCodec (i % static_cast<int> (keel::codecChoices.size()));
        preview.resetPeak();
        std::this_thread::sleep_for (std::chrono::milliseconds (10));
    }
    done = true;
    player.join();
    preview.prepare (96000.0, 2048); // with a codec chosen
    preview.setCodec (0);
    CHECK (preview.getTruePeak() == 0.0f);
}

TEST_CASE ("The preview's audio-thread half allocates nothing", "[codec][realtime]")
{
    const auto audio = music (48000.0, 1.0);
    CodecPreview preview;
    preview.prepare (48000.0, 256);
    preview.setCodec (5);
    std::size_t allocations = 0;
    {
        const keel::test::AllocationCounter counter;
        for (std::size_t at = 0; at + 256 <= audio.size(); at += 256)
        {
            const float* master[] = { audio.data() + at };
            preview.process (master, 1, 256, true, true);
        }
        preview.reset();
        preview.resetPeak();
        allocations = counter.count();
    }
    CHECK (allocations == 0);
}
