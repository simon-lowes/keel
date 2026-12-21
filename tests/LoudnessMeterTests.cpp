#include "AllocationCounter.h"
#include "EbuCases.h"
#include "LoudnessMeter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace
{
    /** One stretch of a stereo sine: level in dBFS (peak), length in seconds. */
    struct Segment
    {
        double levelDb, seconds;
    };

    /** Feeds a sequence of 1 kHz stereo sine segments (EBU Tech 3341/3342 style). */
    void feed (keel::LoudnessMeter& meter, double sampleRate, const std::vector<Segment>& segments, double frequency = 1000.0)
    {
        std::vector<float> left (4096), right (4096);
        double phase = 0.0;
        const double step = 2.0 * std::numbers::pi * frequency / sampleRate;

        for (const auto& segment : segments)
        {
            const double amplitude = std::pow (10.0, segment.levelDb / 20.0);
            auto remaining = static_cast<long> (std::lround (segment.seconds * sampleRate));
            while (remaining > 0)
            {
                const int block = static_cast<int> (std::min<long> (remaining, 4096));
                for (int i = 0; i < block; ++i)
                {
                    left[static_cast<std::size_t> (i)] = right[static_cast<std::size_t> (i)] = static_cast<float> (amplitude * std::sin (phase));
                    phase += step;
                }
                const float* channels[] = { left.data(), right.data() };
                meter.process (channels, 2, block);
                remaining -= block;
            }
        }
    }
}

TEST_CASE ("K-weighting matches the BS.1770 coefficients at 48 kHz", "[engine]")
{
    const auto k = keel::LoudnessMeter::kWeighting (48000.0);
    CHECK_THAT (k[0].b0, WithinAbs (1.53512485958697, 1.0e-9));
    CHECK_THAT (k[0].b1, WithinAbs (-2.69169618940638, 1.0e-9));
    CHECK_THAT (k[0].b2, WithinAbs (1.19839281085285, 1.0e-9));
    CHECK_THAT (k[0].a1, WithinAbs (-1.69065929318241, 1.0e-9));
    CHECK_THAT (k[0].a2, WithinAbs (0.73248077421585, 1.0e-9));
    CHECK_THAT (k[1].a1, WithinAbs (-1.99004745483398, 1.0e-9));
    CHECK_THAT (k[1].a2, WithinAbs (0.99007225036621, 1.0e-9));
}

TEST_CASE ("LoudnessMeter passes the EBU Tech 3341 loudness cases", "[engine]")
{
    const double sampleRate = GENERATE (44100.0, 48000.0, 96000.0);
    CAPTURE (sampleRate);
    keel::LoudnessMeter meter;
    meter.prepare (sampleRate, 2);

    SECTION ("Case 1: -23 dBFS steady reads -23 LUFS momentary, short-term and integrated")
    {
        feed (meter, sampleRate, { { -23.0, 20.0 } });
        CHECK_THAT (meter.getMomentary(), WithinAbs (-23.0, 0.1));
        CHECK_THAT (meter.getShortTerm(), WithinAbs (-23.0, 0.1));
        CHECK_THAT (meter.getIntegrated(), WithinAbs (-23.0, 0.1));
    }
    SECTION ("Case 2: -33 dBFS steady reads -33 LUFS")
    {
        feed (meter, sampleRate, { { -33.0, 20.0 } });
        CHECK_THAT (meter.getMomentary(), WithinAbs (-33.0, 0.1));
        CHECK_THAT (meter.getShortTerm(), WithinAbs (-33.0, 0.1));
        CHECK_THAT (meter.getIntegrated(), WithinAbs (-33.0, 0.1));
    }
    SECTION ("Case 3: relative gate drops the quiet ends")
    {
        feed (meter, sampleRate, { { -36.0, 10.0 }, { -23.0, 60.0 }, { -36.0, 10.0 } });
        CHECK_THAT (meter.getIntegrated(), WithinAbs (-23.0, 0.1));
    }
    SECTION ("Case 4: absolute and relative gates together")
    {
        feed (meter, sampleRate, { { -72.0, 10.0 }, { -36.0, 10.0 }, { -23.0, 60.0 }, { -36.0, 10.0 }, { -72.0, 10.0 } });
        CHECK_THAT (meter.getIntegrated(), WithinAbs (-23.0, 0.1));
    }
    SECTION ("Case 5: power mean of louder and quieter passages")
    {
        feed (meter, sampleRate, { { -26.0, 20.0 }, { -20.0, 20.1 }, { -26.0, 20.0 } });
        CHECK_THAT (meter.getIntegrated(), WithinAbs (-23.0, 0.1));
    }
}

TEST_CASE ("LoudnessMeter passes the EBU Tech 3342 loudness range cases", "[engine]")
{
    keel::LoudnessMeter meter;
    meter.prepare (48000.0, 2);

    SECTION ("Case 1: -20 then -30 dBFS reads 10 LU")
    {
        feed (meter, 48000.0, { { -20.0, 20.0 }, { -30.0, 20.0 } });
        CHECK_THAT (meter.getLoudnessRange(), WithinAbs (10.0, 1.0));
    }
    SECTION ("Case 2: -20 then -15 dBFS reads 5 LU")
    {
        feed (meter, 48000.0, { { -20.0, 20.0 }, { -15.0, 20.0 } });
        CHECK_THAT (meter.getLoudnessRange(), WithinAbs (5.0, 1.0));
    }
    SECTION ("Case 3: -40 then -20 dBFS reads 20 LU")
    {
        feed (meter, 48000.0, { { -40.0, 20.0 }, { -20.0, 20.0 } });
        CHECK_THAT (meter.getLoudnessRange(), WithinAbs (20.0, 1.0));
    }
    SECTION ("Case 4: a five-step ramp reads 15 LU")
    {
        feed (meter, 48000.0, { { -50.0, 20.0 }, { -35.0, 20.0 }, { -20.0, 20.0 }, { -35.0, 20.0 }, { -50.0, 20.0 } });
        CHECK_THAT (meter.getLoudnessRange(), WithinAbs (15.0, 1.0));
    }
}

TEST_CASE ("LoudnessMeter reads true peak within the Tech 3341 tolerance", "[engine]")
{
    // Quarter-rate sines peaking at -6.02 dBFS, at phases that put the samples
    // below the peak. Tolerance +0.2 / -0.4 dB.
    const double phaseDegrees = GENERATE (0.0, 45.0, 60.0, 67.5);
    CAPTURE (phaseDegrees);

    keel::LoudnessMeter meter;
    meter.prepare (48000.0, 1);

    std::vector<float> samples (48000);
    for (std::size_t n = 0; n < samples.size(); ++n)
        samples[n] = static_cast<float> (0.5 * std::sin (std::numbers::pi * 0.5 * static_cast<double> (n) + phaseDegrees * std::numbers::pi / 180.0));
    const float* channels[] = { samples.data() };
    meter.process (channels, 1, static_cast<int> (samples.size()));

    const double expected = 20.0 * std::log10 (0.5);
    CHECK (meter.getTruePeakDb() <= expected + 0.2);
    CHECK (meter.getTruePeakDb() >= expected - 0.4);
    CHECK (meter.getSamplePeakDb() <= expected + 1.0e-4);
}

TEST_CASE ("LoudnessMeter reads silence as minus infinity", "[engine]")
{
    keel::LoudnessMeter meter;
    meter.prepare (48000.0, 2);
    feed (meter, 48000.0, { { -200.0, 5.0 } });
    CHECK (std::isinf (meter.getIntegrated()));
    CHECK (meter.getLoudnessRange() == 0.0);
}

TEST_CASE ("LoudnessMeter doesn't allocate while measuring", "[engine]")
{
    keel::LoudnessMeter meter;
    meter.prepare (48000.0, 2);
    std::vector<float> left (48000, 0.25f), right (48000, -0.25f);
    const float* channels[] = { left.data(), right.data() };

    keel::test::AllocationCounter counter;
    meter.process (channels, 2, 48000);
    meter.getIntegrated();
    meter.getLoudnessRange();
    CHECK (counter.count() == 0);
}

TEST_CASE ("LoudnessMeter passes every generated EBU Tech 3341 and 3342 case", "[engine][ebu]")
{
    const double sampleRate = GENERATE (44100.0, 48000.0, 96000.0);
    CAPTURE (sampleRate);
    for (const auto& r : keel::test::ebu::runAll (sampleRate))
    {
        CAPTURE (r.standard, r.caseNumber, r.reading, r.expected, r.measured);
        CHECK (r.passed());
    }
}

TEST_CASE ("Maximum loudness needs finer steps than the 100 ms updates", "[engine][ebu]")
{
    // Tech 3341 cases 13 and 14: a 400 ms burst that falls between 100 ms updates
    // reads up to about 1 dB low from them; the 10 ms steps catch it.
    for (const auto& r : keel::test::ebu::runAll (48000.0))
        if (r.caseNumber == "13" || r.caseNumber == "14")
        {
            CAPTURE (r.caseNumber, r.hopOnly, r.measured);
            CHECK (r.hopOnly < r.expected - 0.1);
            CHECK (r.passed());
        }
}

TEST_CASE ("Maximum readings reset with the integrated reading", "[engine][ebu]")
{
    keel::LoudnessMeter meter;
    meter.prepare (48000.0, 2);
    feed (meter, 48000.0, { { -20.0, 5.0 } });
    CHECK_THAT (meter.getMaxMomentary(), WithinAbs (-20.0, 0.1));
    CHECK_THAT (meter.getMaxShortTerm(), WithinAbs (-20.0, 0.1));
    feed (meter, 48000.0, { { -200.0, 3.5 } }); // let the windows empty
    meter.resetIntegrated();
    feed (meter, 48000.0, { { -30.0, 5.0 } });
    CHECK_THAT (meter.getMaxMomentary(), WithinAbs (-30.0, 0.1));
    CHECK_THAT (meter.getMaxShortTerm(), WithinAbs (-30.0, 0.1));
}

TEST_CASE ("LoudnessMeter handles non-finite samples at hop boundaries without crashing or latching NaN", "[engine][regression]")
{
    keel::LoudnessMeter meter;
    meter.prepare (48000.0, 2);

    // Inject +Inf on the exact final sample of the 4th 100 ms hop (sample 4800 * 4 - 1),
    // plus -Inf and NaN in subsequent blocks.
    constexpr int fourHops = 4800 * 4;
    std::vector<float> left (fourHops, 0.0f), right (fourHops, 0.0f);
    left[fourHops - 1] = std::numeric_limits<float>::infinity();
    right[fourHops - 1] = -std::numeric_limits<float>::infinity();
    const float* channels[] = { left.data(), right.data() };
    meter.process (channels, 2, fourHops);

    std::fill (left.begin(), left.end(), std::numeric_limits<float>::quiet_NaN());
    std::fill (right.begin(), right.end(), std::numeric_limits<float>::infinity());
    meter.process (channels, 2, fourHops);

    CHECK_FALSE (std::isnan (meter.getMomentary()));
    CHECK_FALSE (std::isnan (meter.getShortTerm()));
    CHECK_FALSE (std::isnan (meter.getIntegrated()));
    CHECK_FALSE (std::isnan (meter.getLoudnessRange()));
    CHECK_FALSE (std::isnan (meter.getTruePeakDb()));
    CHECK_FALSE (std::isnan (meter.getSamplePeakDb()));

    // Subsequent valid audio must still measure accurately (biquads not latched to NaN).
    feed (meter, 48000.0, { { -23.0, 0.5 } });
    meter.resetIntegrated();
    feed (meter, 48000.0, { { -23.0, 5.0 } });
    CHECK_THAT (meter.getMomentary(), WithinAbs (-23.0, 0.1));
    CHECK_THAT (meter.getIntegrated(), WithinAbs (-23.0, 0.1));
}

TEST_CASE ("LoudnessMeter validates invalid sample rates without producing NaN coefficients", "[engine][regression]")
{
    for (double badRate : { 0.0, -48000.0, 100.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() })
    {
        const auto coeff = keel::LoudnessMeter::kWeighting (badRate);
        for (const auto& s : coeff)
        {
            CHECK (std::isfinite (s.b0));
            CHECK (std::isfinite (s.b1));
            CHECK (std::isfinite (s.b2));
            CHECK (std::isfinite (s.a1));
            CHECK (std::isfinite (s.a2));
        }

        keel::LoudnessMeter meter;
        meter.prepare (badRate, 2);
        std::vector<float> left (4800, 0.1f), right (4800, 0.1f);
        const float* channels[] = { left.data(), right.data() };
        meter.process (channels, 2, 4800);
        CHECK_FALSE (std::isnan (meter.getMomentary()));
    }
}
