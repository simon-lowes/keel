#pragma once

// Plays a song through the chain with Aim steering the Input gain, as the plug-in
// does: per 100 ms hop the input is metered before the gain, the gain applied, the
// chain run, the master metered, and Aim's answer used from the next hop on.
// Shared by the tests and tools/measure.

#include "LimiterChain.h"
#include "LoudnessAim.h"
#include "LoudnessMeter.h"
#include "TestSignals.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace keel::test
{

struct AimRun
{
    double finalGainDb = 0.0;
    double settledAfterSeconds = -1.0; // first time Aim reported settled; -1: never
    double laterIntegrated = 0.0;      // the master's integrated loudness over the second half
    double wholeIntegrated = 0.0;      // the master's integrated loudness over the whole run
    float samplePeak = 0.0f;           // of the master, whole run
    bool atLimit = false;
    std::vector<double> gainPerSecond;
};

/** Loops `song` for `seconds` through a chain with `settings`, Aim on with `target`,
    starting from `startGainDb`. */
inline AimRun runAim (const Buffer& song, double seconds, double target, const LimiterChain::Settings& settings, double sampleRate,
                      double startGainDb = 0.0, double lowestDb = 0.0, double highestDb = 24.0)
{
    const int channels = static_cast<int> (song.size());
    const int songLength = static_cast<int> (song[0].size());
    const int hop = static_cast<int> (std::lround (sampleRate * LoudnessAim::hopSeconds));
    const int hops = static_cast<int> (seconds / LoudnessAim::hopSeconds);

    LimiterChain chain;
    chain.prepare (sampleRate, channels, hop, 0.005, 0.1);
    chain.setSettings (settings);
    LoudnessMeter input, output, later;
    input.prepare (sampleRate, channels);
    output.prepare (sampleRate, channels);
    later.prepare (sampleRate, channels);

    LoudnessAim aim;
    aim.setTarget (target);
    aim.setGainRange (lowestDb, highestDb);
    aim.reset();

    AimRun run;
    double gainDb = startGainDb;
    auto block = makeBuffer (channels, hop);
    std::vector<float*> pointers (static_cast<std::size_t> (channels));
    int position = 0;

    for (int h = 0; h < hops; ++h)
    {
        for (int ch = 0; ch < channels; ++ch)
        {
            auto& b = block[static_cast<std::size_t> (ch)];
            for (int i = 0; i < hop; ++i)
                b[static_cast<std::size_t> (i)] = song[static_cast<std::size_t> (ch)][static_cast<std::size_t> ((position + i) % songLength)];
            pointers[static_cast<std::size_t> (ch)] = b.data();
        }
        position = (position + hop) % songLength;

        input.process (pointers.data(), channels, hop);
        const auto gain = static_cast<float> (std::pow (10.0, gainDb / 20.0));
        for (auto& b : block)
            for (auto& v : b)
                v *= gain;
        chain.process (pointers.data(), channels, hop);
        output.process (pointers.data(), channels, hop);
        if (h >= hops / 2)
            later.process (pointers.data(), channels, hop);
        for (auto& b : block)
            for (float v : b)
                run.samplePeak = std::max (run.samplePeak, std::abs (v));

        gainDb = aim.hop (input.getMomentary(), output.getMomentary(), input.getIntegrated(), gainDb);
        if (run.settledAfterSeconds < 0.0 && aim.isSettled())
            run.settledAfterSeconds = (h + 1) * LoudnessAim::hopSeconds;
        if ((h + 1) % 10 == 0)
            run.gainPerSecond.push_back (gainDb);
    }

    run.finalGainDb = gainDb;
    run.laterIntegrated = later.getIntegrated();
    run.wholeIntegrated = output.getIntegrated();
    run.atLimit = aim.isAtLimit();
    return run;
}

/** The master's integrated loudness with `song` looped for `seconds` at a fixed input gain
    (the second half, as runAim measures it). */
inline double fixedGainLoudness (const Buffer& song, double seconds, double gainDb, const LimiterChain::Settings& settings, double sampleRate)
{
    const int channels = static_cast<int> (song.size());
    const int songLength = static_cast<int> (song[0].size());
    const int hop = static_cast<int> (std::lround (sampleRate * LoudnessAim::hopSeconds));
    const int hops = static_cast<int> (seconds / LoudnessAim::hopSeconds);

    LimiterChain chain;
    chain.prepare (sampleRate, channels, hop, 0.005, 0.1);
    chain.setSettings (settings);
    LoudnessMeter later;
    later.prepare (sampleRate, channels);
    auto block = makeBuffer (channels, hop);
    std::vector<float*> pointers (static_cast<std::size_t> (channels));
    const auto gain = static_cast<float> (std::pow (10.0, gainDb / 20.0));
    int position = 0;

    for (int h = 0; h < hops; ++h)
    {
        for (int ch = 0; ch < channels; ++ch)
        {
            auto& b = block[static_cast<std::size_t> (ch)];
            for (int i = 0; i < hop; ++i)
                b[static_cast<std::size_t> (i)] = gain * song[static_cast<std::size_t> (ch)][static_cast<std::size_t> ((position + i) % songLength)];
            pointers[static_cast<std::size_t> (ch)] = b.data();
        }
        position = (position + hop) % songLength;
        chain.process (pointers.data(), channels, hop);
        if (h >= hops / 2)
            later.process (pointers.data(), channels, hop);
    }
    return later.getIntegrated();
}

/** The input gain (dB) at which the master reaches `target`, by bisection (to 0.005 dB). */
inline double idealGain (const Buffer& song, double seconds, double target, const LimiterChain::Settings& settings, double sampleRate)
{
    double low = 0.0, high = 24.0;
    while (high - low > 0.005)
    {
        const double middle = 0.5 * (low + high);
        (fixedGainLoudness (song, seconds, middle, settings, sampleRate) < target ? low : high) = middle;
    }
    return 0.5 * (low + high);
}

} // namespace keel::test
