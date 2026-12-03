#include "Macros.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstring>
#include <random>

namespace
{
    keel::LimiterChain::Settings typical()
    {
        keel::LimiterChain::Settings s;
        s.attackSeconds = 0.0015;
        s.releaseSeconds = 0.05;
        s.lowEndHold = 1.0;
        s.releaseAdaptivity = 0.5;
        s.ride = 0.3;
        s.stereoLink = 0.8;
        s.lowBandLink = 0.6;
        s.lowWeight = 1.0;
        s.clipBalance = 0.2;
        s.clipKnee = 0.3;
        return s;
    }

    bool identical (const keel::LimiterChain::Settings& a, const keel::LimiterChain::Settings& b)
    {
        return a.ceiling == b.ceiling && a.attackSeconds == b.attackSeconds && a.holdSeconds == b.holdSeconds
            && a.releaseSeconds == b.releaseSeconds && a.lowEndHold == b.lowEndHold
            && a.releaseAdaptivity == b.releaseAdaptivity && a.ride == b.ride
            && a.rideReleaseSeconds == b.rideReleaseSeconds && a.oversampling == b.oversampling
            && a.truePeak == b.truePeak && a.truePeakFactor == b.truePeakFactor && a.stereoLink == b.stereoLink
            && a.lowBandLink == b.lowBandLink && a.lowWeight == b.lowWeight && a.midWeight == b.midWeight
            && a.highWeight == b.highWeight && a.msLink == b.msLink && a.clipBalance == b.clipBalance
            && a.clipKnee == b.clipKnee && a.clipOrder == b.clipOrder;
    }

    bool inRange (const keel::LimiterChain::Settings& s)
    {
        using namespace keel::macros;
        auto unit = [] (double v) { return v >= 0.0 && v <= 1.0; };
        return s.attackSeconds >= minAttackSeconds && s.attackSeconds <= maxAttackSeconds
            && s.releaseSeconds >= minReleaseSeconds && s.releaseSeconds <= maxReleaseSeconds
            && unit (s.lowEndHold) && unit (s.releaseAdaptivity) && unit (s.ride) && unit (s.lowBandLink)
            && unit (s.clipBalance) && unit (s.clipKnee) && s.lowWeight >= 0.0 && s.lowWeight <= maxWeight;
    }
}

TEST_CASE ("Neutral macros change nothing at all", "[macros]")
{
    std::mt19937 random (7);
    std::uniform_real_distribution<double> unit (0.0, 1.0);

    for (int trial = 0; trial < 200; ++trial)
    {
        auto s = typical();
        s.attackSeconds = 0.00005 + unit (random) * 0.00495;
        s.releaseSeconds = 0.001 + unit (random) * 0.999;
        s.ride = unit (random);
        s.lowEndHold = unit (random);
        s.lowBandLink = unit (random);
        s.lowWeight = unit (random) * 3.9;
        s.clipBalance = unit (random);
        s.clipKnee = unit (random);
        REQUIRE (identical (keel::macros::apply (s, {}), s));
    }
}

TEST_CASE ("Punch / Density moves timing in opposite directions", "[macros]")
{
    const auto base = typical();
    const auto dense = keel::macros::apply (base, { 1.0, 0.0, 0.0 });
    const auto punchy = keel::macros::apply (base, { -1.0, 0.0, 0.0 });

    CHECK (dense.attackSeconds > base.attackSeconds);
    CHECK (dense.releaseSeconds < base.releaseSeconds);
    CHECK (dense.ride > base.ride);
    CHECK (dense.releaseAdaptivity > base.releaseAdaptivity);

    CHECK (punchy.attackSeconds < base.attackSeconds);
    CHECK (punchy.releaseSeconds > base.releaseSeconds);
    CHECK (punchy.ride < base.ride);

    // Only the timing moves.
    CHECK (dense.clipBalance == base.clipBalance);
    CHECK (dense.lowEndHold == base.lowEndHold);
}

TEST_CASE ("Low-end Stability steadies the bass", "[macros]")
{
    auto base = typical();
    base.lowEndHold = 0.5;
    const auto up = keel::macros::apply (base, { 0.0, 1.0, 0.0 });
    const auto down = keel::macros::apply (base, { 0.0, -1.0, 0.0 });

    CHECK (up.lowEndHold == 1.0);
    CHECK (up.lowBandLink == 1.0);
    CHECK (up.lowWeight < base.lowWeight);
    CHECK (down.lowEndHold == 0.0);
    CHECK (down.lowWeight > base.lowWeight);
    CHECK (up.attackSeconds == base.attackSeconds);
}

TEST_CASE ("Edge hands more of the work to a harder clipper", "[macros]")
{
    const auto base = typical();
    const auto up = keel::macros::apply (base, { 0.0, 0.0, 1.0 });
    const auto down = keel::macros::apply (base, { 0.0, 0.0, -1.0 });

    CHECK (up.clipBalance > base.clipBalance);
    CHECK (up.clipKnee == 0.0);
    CHECK (down.clipBalance == 0.0);
    CHECK (down.clipKnee == 1.0);
}

TEST_CASE ("Macros move smoothly and never leave the controls' ranges", "[macros]")
{
    std::mt19937 random (11);
    std::uniform_real_distribution<double> bipolar (-1.0, 1.0), unit (0.0, 1.0);

    for (int trial = 0; trial < 2000; ++trial)
    {
        auto s = typical();
        s.attackSeconds = trial % 2 ? keel::macros::maxAttackSeconds : keel::macros::minAttackSeconds;
        s.releaseSeconds = trial % 3 ? keel::macros::maxReleaseSeconds : keel::macros::minReleaseSeconds;
        s.ride = unit (random);
        s.lowWeight = trial % 5 ? keel::macros::maxWeight : 0.0;
        s.clipBalance = unit (random);

        const keel::MacroValues m { bipolar (random) * 1.5, bipolar (random) * 1.5, bipolar (random) * 1.5 };
        REQUIRE (inRange (keel::macros::apply (s, m)));
    }

    // Monotonic: a little more density, a little faster release.
    const auto base = typical();
    double previous = 1.0e9;
    for (int i = -10; i <= 10; ++i)
    {
        const double release = keel::macros::apply (base, { i / 10.0, 0.0, 0.0 }).releaseSeconds;
        REQUIRE (release <= previous);
        previous = release;
    }
}
