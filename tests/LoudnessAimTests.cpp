// Aim: steers the Input gain until the master's integrated loudness reaches a
// target. The first tests drive it with a model chain whose lift is known
// exactly; the last ones play real audio through the limiter.

#include "AimSimulation.h"
#include "AllocationCounter.h"
#include "LoudnessAim.h"
#include "QualityMeasures.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

using Catch::Matchers::WithinAbs;

namespace
{
    /** A model chain: the master is the input plus lift(gain). Returns the gain after `hops` hops. */
    template <typename Lift>
    double drive (keel::LoudnessAim& aim, Lift lift, int hops, double inputLufs = -20.0, double startGain = 0.0)
    {
        double gain = startGain;
        for (int h = 0; h < hops; ++h)
            gain = aim.hop (inputLufs, inputLufs + lift (gain), inputLufs, gain);
        return gain;
    }

    keel::LoudnessAim makeAim (double target)
    {
        keel::LoudnessAim aim;
        aim.setTarget (target);
        aim.setGainRange (0.0, 24.0);
        aim.reset();
        return aim;
    }
}

TEST_CASE ("Aim reaches the target through a linear chain", "[aim]")
{
    // No limiting: the lift is the gain, so the gain needed is target - input.
    auto aim = makeAim (-11.0);
    const double gain = drive (aim, [] (double g) { return g; }, 200);
    CHECK_THAT (gain, WithinAbs (9.0, 0.011));
    CHECK (aim.isSettled());
    CHECK_FALSE (aim.isAtLimit());
}

TEST_CASE ("Aim closes in without overshooting, whatever the slope", "[aim]")
{
    // A limiter adds less lift than gain. With any slope from 0.3 to 1 (held constant
    // here), the error must shrink at every step and never change sign by more than
    // the deadband.
    for (double slope : { 1.0, 0.8, 0.55, 0.3 })
    {
        auto aim = makeAim (-14.0);
        auto lift = [slope] (double g) { return slope * g; };
        const double needed = -14.0 - -20.0;
        double gain = 0.0, previousError = needed;
        for (int h = 0; h < 2000; ++h)
        {
            gain = aim.hop (-20.0, -20.0 + lift (gain), -20.0, gain);
            const double error = needed - lift (gain);
            CHECK (std::abs (error) <= std::abs (previousError) + 1.0e-9);
            CHECK (error > -0.5 * needed); // never far past the target
            previousError = error;
        }
        INFO ("slope " << slope);
        CHECK (std::abs (needed - lift (gain)) <= keel::LoudnessAim::deadbandLu + 0.01);
    }
}

TEST_CASE ("Aim stops at the ends of the Input range and says so", "[aim]")
{
    SECTION ("too quiet to reach")
    {
        auto aim = makeAim (-6.0);
        const double gain = drive (aim, [] (double g) { return 0.2 * g; }, 3000);
        CHECK_THAT (gain, WithinAbs (24.0, 1.0e-9));
        CHECK (aim.isAtLimit());
        CHECK_FALSE (aim.isSettled());
    }
    SECTION ("already louder than the target")
    {
        auto aim = makeAim (-24.0);
        const double gain = drive (aim, [] (double g) { return g; }, 500);
        CHECK_THAT (gain, WithinAbs (0.0, 1.0e-9));
        CHECK (aim.isAtLimit());
    }
}

TEST_CASE ("Aim ignores silence and starts again when the gain is moved", "[aim]")
{
    auto aim = makeAim (-11.0);
    const double inf = std::numeric_limits<double>::infinity();

    // Silence, or nothing integrated yet: no measurement, no move.
    for (int h = 0; h < 500; ++h)
        CHECK (aim.hop (-inf, -inf, -inf, 3.0) == 3.0);
    for (int h = 0; h < 500; ++h)
        CHECK (aim.hop (-80.0, -77.0, -80.0, 3.0) == 3.0);
    CHECK_FALSE (aim.hasMeasured());

    // The user moves Input mid-window: the hop answers with the gain asked for and
    // measures again from scratch at the gain in effect, so a half window at the old
    // gain never counts.
    auto lift = [] (double g) { return g; };
    for (int h = 0; h < 10; ++h)
        aim.hop (-20.0, -20.0 + lift (3.0), -20.0, 3.0);
    CHECK (aim.hop (-20.0, -20.0 + lift (5.0), -20.0, 5.0) == 3.0);
    CHECK_FALSE (aim.hasMeasured());

    // After reset() it adopts the gain in effect and converges from there.
    aim.reset();
    const double gain = drive (aim, lift, 200, -20.0, 5.0);
    CHECK_THAT (gain, WithinAbs (9.0, 0.011));
}

TEST_CASE ("Aim allocates nothing", "[aim]")
{
    auto aim = makeAim (-11.0);
    keel::test::AllocationCounter counter;
    drive (aim, [] (double g) { return 0.5 * g; }, 1000);
    aim.reset();
    drive (aim, [] (double g) { return g; }, 100);
    CHECK (counter.count() == 0);
}

TEST_CASE ("Aim brings a limited drum loop to the target", "[aim]")
{
    // Clear's settings, true peak, -1 dB ceiling: the gain moves into real limiting,
    // where the lift's slope falls well below 1.
    constexpr double rate = 48000.0;
    keel::LimiterChain::Settings s;
    s.ceiling = std::pow (10.0, -1.0 / 20.0);
    s.oversampling = 4;
    s.truePeak = true;
    s.lowEndHold = 1.0;
    auto song = keel::test::makeDrumLoop (2, static_cast<int> (4.0 * rate), rate);
    for (auto& channel : song)
        for (auto& v : channel)
            v *= static_cast<float> (s.ceiling);

    const auto run = keel::test::runAim (song, 30.0, -11.0, s, rate);
    CHECK_THAT (run.laterIntegrated, WithinAbs (-11.0, 0.15));
    CHECK (run.settledAfterSeconds > 0.0);
    CHECK (run.settledAfterSeconds < 15.0);
    CHECK (run.finalGainDb > 6.0); // real limiting: well past the 1.7 dB a linear chain would need
    CHECK (20.0 * std::log10 (run.samplePeak) <= -1.0);
}

TEST_CASE ("Aim counts every level the song has played and not only the window's", "[aim]")
{
    // A model song, looped: 50 s of a quiet verse at -30 LUFS, then 22 s of a loud
    // chorus at -16 LUFS. The model chain lifts the verse by the gain and caps the
    // chorus at -9 LUFS, as a limiter would. Aim's windows (2, 16, 32, then 64 s)
    // never line up with the 72 s loop, so a window always holds a different share of
    // verse and chorus than the song does. Once the song has played through, the gain
    // must only move towards the ideal and land where the master's integrated loudness
    // over whole passes is the target.
    constexpr double target = -12.0;
    auto momentaryIn = [] (int hop) { return (hop % 720) < 500 ? -30.0 : -16.0; };
    auto momentaryOut = [] (double in, double gain) { return in < -20.0 ? in + gain : std::min (in + gain, -9.0); };

    // The integrated loudness of one pass at a fixed gain (both sections pass both gates here).
    auto integrated = [&] (double gain)
    {
        const double verse = std::pow (10.0, momentaryOut (-30.0, gain) / 10.0);
        const double chorus = std::pow (10.0, momentaryOut (-16.0, gain) / 10.0);
        return 10.0 * std::log10 ((500.0 * verse + 220.0 * chorus) / 720.0);
    };
    double low = 0.0, high = 24.0;
    while (high - low > 1.0e-6)
        (integrated (0.5 * (low + high)) < target ? low : high) = 0.5 * (low + high);
    const double ideal = 0.5 * (low + high);

    // The input's integrated loudness as the meter would report it so far.
    auto aim = makeAim (target);
    double gain = 0.0, verseHops = 0.0, chorusHops = 0.0, distance = 24.0;
    for (int h = 0; h < 720 * 8; ++h)
    {
        const double in = momentaryIn (h);
        (in < -20.0 ? verseHops : chorusHops) += 1.0;
        const double inputIntegrated = 10.0 * std::log10 ((verseHops * 1.0e-3 + chorusHops * std::pow (10.0, -1.6)) / (verseHops + chorusHops));
        gain = aim.hop (in, momentaryOut (in, gain), inputIntegrated, gain);
        if (h >= 720)
        {
            CHECK (std::abs (gain - ideal) <= distance + 1.0e-9);
            distance = std::abs (gain - ideal);
        }
    }
    INFO ("ideal " << ideal << " dB, found " << gain << " dB");
    CHECK (std::abs (integrated (gain) - target) <= keel::LoudnessAim::deadbandLu + 0.02);
}

TEST_CASE ("Aim lands a steady, heavily limited loop on the target", "[aim]")
{
    // Deep limiting (about 16 dB of Input): a 2 s window meets each of the loop's
    // levels only once or twice, so a level's own ratio is noisy and Aim draws it
    // towards the window's overall ratio. Read level by level without that, the
    // harness's loop at -9 LUFS ended 0.19 LU short with Input 0.58 dB low.
    constexpr double rate = 44100.0;
    keel::LimiterChain::Settings s;
    s.ceiling = std::pow (10.0, -1.0 / 20.0);
    s.oversampling = 4;
    s.truePeak = true;
    s.lowEndHold = 1.0;
    auto song = keel::test::makeDrumLoop (2, static_cast<int> (8.0 * rate), rate);
    for (auto& channel : song)
        for (auto& v : channel)
            v *= static_cast<float> (s.ceiling);

    const auto run = keel::test::runAim (song, 40.0, -9.0, s, rate);
    INFO ("found " << run.finalGainDb << " dB");
    CHECK_THAT (run.laterIntegrated, WithinAbs (-9.0, 0.05));
    CHECK (20.0 * std::log10 (run.samplePeak) <= -1.0);
}
