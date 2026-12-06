#include "DeliverySpec.h"
#include "LoudnessMeter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <limits>
#include <string_view>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;
using keel::delivery::check;
using keel::delivery::Loudness;

namespace
{
    const keel::DeliverySpec& spec (const char* name)
    {
        for (const auto& s : keel::delivery::specs)
            if (std::string_view (s.name) == name)
                return s;
        FAIL ("no spec named " << name);
        return keel::delivery::specs[0];
    }

    /** Meters a stereo 1 kHz sine at a peak level (dBFS) for some seconds. */
    keel::LoudnessMeter metered (double levelDb, double seconds, double sampleRate = 48000.0)
    {
        keel::LoudnessMeter meter;
        meter.prepare (sampleRate, 2);
        std::vector<float> block (4800);
        const double amplitude = std::pow (10.0, levelDb / 20.0);
        const double step = 2.0 * std::numbers::pi * 1000.0 / sampleRate;
        double phase = 0.0;
        for (long done = 0; done < std::lround (seconds * sampleRate); done += 4800)
        {
            for (auto& x : block)
            {
                x = static_cast<float> (amplitude * std::sin (phase));
                phase += step;
            }
            const float* channels[] = { block.data(), block.data() };
            meter.process (channels, 2, 4800);
        }
        return meter;
    }
} // namespace

TEST_CASE ("Delivery specs carry the published figures", "[engine][delivery]")
{
    const auto& r128 = spec ("EBU R 128");
    CHECK (r128.referenceLufs == -23.0);
    CHECK (r128.lowestLufs == -24.0);
    CHECK (r128.highestLufs == -22.0);
    CHECK (r128.truePeakLimitDb == -1.0);

    const auto& a85 = spec ("ATSC A/85");
    CHECK (a85.referenceLufs == -24.0);
    CHECK (a85.lowestLufs == -26.0);
    CHECK (a85.highestLufs == -22.0);
    CHECK (a85.truePeakLimitDb == -2.0);

    const auto& stream = spec ("A/85 streaming");
    CHECK (stream.lowestLufs == -27.0);
    CHECK (stream.highestLufs == -23.0);
    CHECK (stream.truePeakLimitDb == -2.0);

    const auto& spotify = spec ("Spotify");
    CHECK_FALSE (spotify.checksLoudness);
    CHECK (spotify.truePeakLimitDb == -1.0);
    CHECK (spotify.louderLimitDb == -2.0);
    CHECK (spotify.louderAboveLufs == -14.0);

    const auto& trb32 = spec ("ARIB TR-B32");
    CHECK (trb32.checksLoudness);
    CHECK (trb32.referenceLufs == -24.0);
    CHECK (trb32.lowestLufs == -25.0);
    CHECK (trb32.highestLufs == -23.0);
    CHECK (trb32.truePeakLimitDb == -1.0);
    CHECK (trb32.louderLimitDb == -1.0);
}

TEST_CASE ("Delivery specs keep their order: saved Delivery Check choices index into it", "[engine][delivery]")
{
    REQUIRE (keel::delivery::specs.size() == 5);
    CHECK (std::string_view (keel::delivery::specs[0].name) == "EBU R 128");
    CHECK (std::string_view (keel::delivery::specs[1].name) == "ATSC A/85");
    CHECK (std::string_view (keel::delivery::specs[2].name) == "A/85 streaming");
    CHECK (std::string_view (keel::delivery::specs[3].name) == "Spotify");
    CHECK (std::string_view (keel::delivery::specs[4].name) == "ARIB TR-B32");
}

TEST_CASE ("Delivery check: TR-B32 sits between R 128 and A/85", "[engine][delivery]")
{
    const auto& trb32 = spec ("ARIB TR-B32");

    // A/85's target, R 128's peak limit.
    CHECK (check (trb32, -24.0, -1.0).complies());
    CHECK (check (trb32, -24.0, -1.5).complies());
    CHECK_FALSE (check (spec ("ATSC A/85"), -24.0, -1.5).complies());
    CHECK_FALSE (check (trb32, -24.0, -0.9).truePeakOk);

    // ±1 LKFS, edges inclusive as displayed: tighter than A/85's ±2.
    CHECK (check (trb32, -23.04, -3.0).loudness == Loudness::within);
    CHECK (check (trb32, -22.94, -3.0).loudness == Loudness::tooLoud);
    CHECK (check (trb32, -25.04, -3.0).loudness == Loudness::within);
    CHECK (check (trb32, -25.06, -3.0).loudness == Loudness::tooQuiet);
    CHECK (check (spec ("ATSC A/85"), -22.5, -3.0).loudness == Loudness::within);
    CHECK (check (trb32, -22.5, -3.0).loudness == Loudness::tooLoud);

    // R 128's -23 LUFS is TR-B32's upper edge; -22.5 passes R 128 only.
    CHECK (check (trb32, -23.0, -3.0).complies());
    CHECK (check (spec ("EBU R 128"), -22.5, -3.0).complies());

    const auto v = check (trb32, -26.0, -2.0);
    CHECK (v.loudness == Loudness::tooQuiet);
    CHECK_THAT (v.offsetLu, WithinAbs (-2.0, 1.0e-12));
}

TEST_CASE ("Delivery check: loudness window and true-peak limit", "[engine][delivery]")
{
    const auto& r128 = spec ("EBU R 128");

    SECTION ("On target with headroom complies")
    {
        const auto v = check (r128, -23.0, -3.0);
        CHECK (v.loudness == Loudness::within);
        CHECK (v.truePeakOk);
        CHECK (v.complies());
        CHECK_THAT (v.offsetLu, WithinAbs (0.0, 1.0e-12));
        CHECK_THAT (v.truePeakMarginDb, WithinAbs (2.0, 1.0e-12));
    }
    SECTION ("Window edges are inclusive, as displayed")
    {
        CHECK (check (r128, -22.04, -3.0).loudness == Loudness::within); // reads -22.0
        CHECK (check (r128, -21.96, -3.0).loudness == Loudness::within);  // also reads -22.0
        CHECK (check (r128, -21.94, -3.0).loudness == Loudness::tooLoud); // reads -21.9
        CHECK (check (r128, -24.04, -3.0).loudness == Loudness::within);  // reads -24.0
        CHECK (check (r128, -24.06, -3.0).loudness == Loudness::tooQuiet); // reads -24.1
    }
    SECTION ("A peak limited to the limit reads the limit and complies")
    {
        CHECK (check (r128, -23.0, -1.03).truePeakOk);  // reads -1.0
        CHECK_FALSE (check (r128, -23.0, -0.94).truePeakOk); // reads -0.9
        CHECK_THAT (check (r128, -23.0, -0.5).truePeakMarginDb, WithinAbs (-0.5, 1.0e-12));
    }
    SECTION ("Too loud fails even with a clean peak")
    {
        const auto v = check (r128, -14.0, -1.0);
        CHECK (v.loudness == Loudness::tooLoud);
        CHECK_FALSE (v.complies());
        CHECK_THAT (v.offsetLu, WithinAbs (9.0, 1.0e-12));
    }
    SECTION ("Nothing measured yet is not a pass")
    {
        const auto v = check (r128, -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity());
        CHECK (v.loudness == Loudness::noReading);
        CHECK (v.truePeakOk);
        CHECK_FALSE (v.complies());
    }
    SECTION ("A/85 asks for 1 dB more peak headroom than R 128")
    {
        CHECK (check (r128, -24.0, -1.5).complies());
        CHECK_FALSE (check (spec ("ATSC A/85"), -24.0, -1.5).complies());
        CHECK (check (spec ("ATSC A/85"), -24.0, -2.0).complies());
    }
}

TEST_CASE ("Delivery check: Spotify reports loudness and tightens the peak limit for loud masters", "[engine][delivery]")
{
    const auto& spotify = spec ("Spotify");

    const auto quiet = check (spotify, -16.0, -1.0);
    CHECK (quiet.loudness == Loudness::notChecked);
    CHECK (quiet.truePeakLimitDb == -1.0);
    CHECK (quiet.complies());
    CHECK_THAT (quiet.offsetLu, WithinAbs (-2.0, 1.0e-12));

    const auto atTarget = check (spotify, -14.0, -1.0); // not louder than -14: -1 dBTP applies
    CHECK (atTarget.truePeakLimitDb == -1.0);
    CHECK (atTarget.complies());

    const auto loud = check (spotify, -9.0, -1.0);
    CHECK (loud.truePeakLimitDb == -2.0);
    CHECK_FALSE (loud.complies());
    CHECK_THAT (loud.offsetLu, WithinAbs (5.0, 1.0e-12)); // turned down 5 dB
    CHECK (check (spotify, -9.0, -2.0).complies());
}

TEST_CASE ("Delivery check on metered EBU Tech 3341 signals", "[engine][delivery]")
{
    // Tech 3341 case 1: stereo 1 kHz at -23 dBFS reads -23 LUFS; its true peak is -23 dBTP.
    auto meter = metered (-23.0, 20.0);
    CHECK (check (spec ("EBU R 128"), meter.getIntegrated(), meter.getTruePeakDb()).complies());
    CHECK (check (spec ("ATSC A/85"), meter.getIntegrated(), meter.getTruePeakDb()).complies());
    CHECK (check (spec ("A/85 streaming"), meter.getIntegrated(), meter.getTruePeakDb()).complies());
    CHECK (check (spec ("ARIB TR-B32"), meter.getIntegrated(), meter.getTruePeakDb()).complies());

    // Case 2: -33 dBFS is too quiet for every broadcast spec.
    meter = metered (-33.0, 20.0);
    CHECK (check (spec ("EBU R 128"), meter.getIntegrated(), meter.getTruePeakDb()).loudness == Loudness::tooQuiet);
    CHECK (check (spec ("ATSC A/85"), meter.getIntegrated(), meter.getTruePeakDb()).loudness == Loudness::tooQuiet);

    // A -1.5 dBFS sine: above A/85's -2 dBTP; louder than -14 LUFS, so Spotify's -2 dBTP applies too;
    // within R 128's -1 dBTP.
    meter = metered (-1.5, 10.0);
    CHECK_FALSE (check (spec ("ATSC A/85"), meter.getIntegrated(), meter.getTruePeakDb()).truePeakOk);
    CHECK_FALSE (check (spec ("Spotify"), meter.getIntegrated(), meter.getTruePeakDb()).truePeakOk);
    CHECK (check (spec ("EBU R 128"), meter.getIntegrated(), meter.getTruePeakDb()).truePeakOk);
}

TEST_CASE ("Delivery check: Custom takes a target, tolerance and true-peak limit", "[engine][delivery]")
{
    using keel::delivery::custom;

    // A client's -16 LUFS ±0.5 LU at -1.5 dBTP.
    const auto s = custom (-16.0, 0.5, -1.5);
    CHECK (std::string_view (s.name) == "Custom");
    CHECK (s.checksLoudness);
    CHECK (s.referenceLufs == -16.0);
    CHECK (s.lowestLufs == -16.5);
    CHECK (s.highestLufs == -15.5);
    CHECK (s.truePeakLimitDb == -1.5);
    CHECK (s.louderLimitDb == -1.5);

    CHECK (check (s, -16.0, -1.5).complies());
    CHECK (check (s, -15.54, -1.5).complies());             // displays -15.5: the edge, inclusive
    CHECK (check (s, -15.44, -2.0).loudness == Loudness::tooLoud); // displays -15.4
    CHECK (check (s, -16.56, -2.0).loudness == Loudness::tooQuiet); // displays -16.6
    CHECK_FALSE (check (s, -16.0, -1.44).truePeakOk);      // displays -1.4
    CHECK (check (s, -16.0, -1.46).truePeakOk);            // displays -1.5

    const auto v = check (s, -18.0, -3.0);
    CHECK_THAT (v.offsetLu, WithinAbs (-2.0, 1.0e-12));
}

TEST_CASE ("Delivery check: Custom reads float controls as displayed", "[engine][delivery]")
{
    using keel::delivery::custom;

    // Float parameters hand over -14.3f, 0.2f and -0.7f, not their decimal values.
    const auto s = custom (-14.3f, 0.2f, -0.7f);
    CHECK (s.referenceLufs == -14.3);
    CHECK (s.lowestLufs == -14.5);
    CHECK (s.highestLufs == -14.1);
    CHECK (s.truePeakLimitDb == -0.7);
    CHECK (check (s, -14.5, -0.7).complies());
    CHECK (check (s, -14.1, -0.7).complies());

    // A step-snapped parameter can arrive an ulp off (-0.99999994f): same spec.
    const auto snapped = custom (-14.0f, 1.0f, std::nextafter (-1.0f, 0.0f));
    CHECK (snapped.truePeakLimitDb == -1.0);
    CHECK (check (snapped, -14.0, -1.0).complies());

    // Tolerance 0: only the target itself, as displayed.
    const auto exact = custom (-14.0, 0.0, -1.0);
    CHECK (check (exact, -14.04, -1.0).complies());
    CHECK (check (exact, -13.96, -1.0).complies());
    CHECK (check (exact, -14.06, -1.0).loudness == Loudness::tooQuiet);
    CHECK (check (exact, -13.94, -1.0).loudness == Loudness::tooLoud);
}

TEST_CASE ("Delivery check: Custom clamps to its controls' ranges", "[engine][delivery]")
{
    using namespace keel::delivery;

    const auto low = custom (-60.0, -3.0, -20.0);
    CHECK (low.referenceLufs == customLowestTarget);
    CHECK (low.lowestLufs == customLowestTarget);
    CHECK (low.highestLufs == customLowestTarget);
    CHECK (low.truePeakLimitDb == customLowestPeak);

    const auto high = custom (0.0, 9.0, 3.0);
    CHECK (high.referenceLufs == customHighestTarget);
    CHECK (high.highestLufs == customHighestTarget + customHighestTolerance);
    CHECK (high.truePeakLimitDb == customHighestPeak);
}

TEST_CASE ("Delivery check: Custom set to a published spec's figures agrees with it", "[engine][delivery]")
{
    const auto asR128 = keel::delivery::custom (-23.0, 1.0, -1.0);
    const auto& r128 = spec ("EBU R 128");
    for (double lufs = -26.0; lufs <= -20.0; lufs += 0.05)
        for (double peak = -2.0; peak <= 0.0; peak += 0.05)
        {
            const auto a = check (asR128, lufs, peak), b = check (r128, lufs, peak);
            REQUIRE (a.complies() == b.complies());
            REQUIRE (a.loudness == b.loudness);
            REQUIRE (a.truePeakOk == b.truePeakOk);
        }
}
