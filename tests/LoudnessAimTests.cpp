// Aim: steers the Input gain until the master's integrated loudness reaches a
// target. The first tests drive it with a model chain whose lift is known
// exactly; the last ones play real audio through the limiter.

#include "AimSimulation.h"
#include "AllocationCounter.h"
#include "LoudnessAim.h"
#include "QualityMeasures.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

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

TEST_CASE ("Aim played once through a song that gets louder lands on the target", "[aim]")
{
    // A quiet intro and verse, then a loud chorus, played once from Input 0 dB. Aim
    // climbs on the quiet part; the chorus must bring it back down, since what it
    // learned is per drive level, not per section. A bounce at the Input it leaves
    // must read within 0.3 LU of the target (the window-based Aim it replaced read 1.2 LU loud here).
    constexpr double rate = 44100.0;
    keel::LimiterChain::Settings s;
    s.ceiling = std::pow (10.0, -1.0 / 20.0);
    s.oversampling = 4;
    s.truePeak = true;
    s.lowEndHold = 1.0;

    keel::test::Buffer song (2);
    auto add = [&song] (const keel::test::Buffer& part, double gain)
    {
        for (std::size_t ch = 0; ch < 2; ++ch)
            for (float v : part[ch])
                song[ch].push_back (static_cast<float> (gain * v));
    };
    add (keel::test::makeSustained (2, static_cast<int> (8.0 * rate), rate), 0.25);
    add (keel::test::makeMix (2, static_cast<int> (16.0 * rate), rate, 3), 0.3);
    add (keel::test::makeDrumLoop (2, static_cast<int> (24.0 * rate), rate, 4), 0.9);
    for (auto& channel : song)
        for (auto& v : channel)
            v *= static_cast<float> (s.ceiling);
    const double seconds = static_cast<double> (song[0].size()) / rate;

    const auto run = keel::test::runAim (song, seconds, -11.0, s, rate);
    const double bounce = keel::test::fixedGainLoudness (song, 2.0 * seconds, run.finalGainDb, s, rate);
    INFO ("Input " << run.finalGainDb << " dB, bounce " << bounce << " LUFS");
    CHECK_THAT (bounce, WithinAbs (-11.0, 0.3));
    CHECK (20.0 * std::log10 (run.samplePeak) <= -1.0);
}

TEST_CASE ("Aim keeps what it learned when Input is moved from outside", "[aim]")
{
    // A model chain that limits above -14 LUFS of drive. After converging, the gain
    // in effect jumps (the user moved Input) and comes back: the next solve answers
    // as before, since the drive curve doesn't depend on the gain.
    auto lift = [] (double g) { const double d = -20.0 + g; return (d > -14.0 ? -14.0 + 0.4 * (d + 14.0) : d) + 20.0; };
    auto aim = makeAim (-12.0);
    double gain = drive (aim, lift, 400);
    const double settledGain = gain;
    CHECK (aim.isSettled());
    CHECK_THAT (-20.0 + lift (gain), WithinAbs (-12.0, keel::LoudnessAim::deadbandLu + 0.01));
    for (int h = 0; h < 3; ++h)
        aim.hop (-20.0, -20.0 + lift (2.0), -20.0, 2.0);
    gain = drive (aim, lift, 100, -20.0, settledGain);
    CHECK_THAT (gain, WithinAbs (settledGain, 0.011));
}
