#include "AllocationCounter.h"
#include "Dither.h"
#include "LimiterChain.h"
#include "QualityMeasures.h"
#include "TestSignals.h"
#include "TruePeakInterpolator.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <complex>
#include <numbers>

namespace
{
    std::vector<float> run (keel::Dither& dither, std::vector<float> signal, double ceiling = 1.0)
    {
        for (std::size_t start = 0; start < signal.size(); start += 333)
        {
            float* p[] = { signal.data() + start };
            dither.process (p, 1, static_cast<int> (std::min<std::size_t> (333, signal.size() - start)), ceiling);
        }
        return signal;
    }

    /** Amplitude of the component at `frequency` (least squares on sine and cosine). */
    double amplitudeAt (const std::vector<float>& x, double sampleRate, double frequency)
    {
        double s = 0.0, c = 0.0;
        for (std::size_t n = 0; n < x.size(); ++n)
        {
            const double w = 2.0 * std::numbers::pi * frequency * static_cast<double> (n) / sampleRate;
            s += x[n] * std::sin (w);
            c += x[n] * std::cos (w);
        }
        return 2.0 * std::hypot (s, c) / static_cast<double> (x.size());
    }

    double rms (const std::vector<float>& x)
    {
        double sum = 0.0;
        for (float v : x)
            sum += static_cast<double> (v) * v;
        return std::sqrt (sum / static_cast<double> (x.size()));
    }

    /** Power below about 3 kHz at 48 kHz (a 16-sample moving average), relative to the total. */
    double lowShare (const std::vector<float>& x)
    {
        double low = 0.0, total = 0.0, window = 0.0;
        for (std::size_t n = 0; n < x.size(); ++n)
        {
            window += x[n] - (n >= 16 ? x[n - 16] : 0.0f);
            low += (window / 16.0) * (window / 16.0);
            total += static_cast<double> (x[n]) * x[n];
        }
        return low / total;
    }
}

TEST_CASE ("Dither off passes audio through untouched", "[engine][dither]")
{
    keel::Dither dither;
    dither.setBits (0);
    std::mt19937 random (1);
    auto input = keel::test::makeBandLimited (1, 20000, 48000.0, 20000.0, 0.9, random)[0];
    CHECK (run (dither, input) == input);
}

TEST_CASE ("Dithered samples sit on the word-length grid, near the input and under the ceiling", "[engine][dither]")
{
    const int bits = GENERATE (16, 20, 24);
    const auto shape = GENERATE (keel::Dither::Shape::flat, keel::Dither::Shape::gentle, keel::Dither::Shape::hearing);
    CAPTURE (bits, static_cast<int> (shape));

    keel::Dither dither;
    dither.prepare (48000.0);
    dither.setBits (bits);
    dither.setShape (shape);
    const double lsb = keel::Dither::lsbFor (bits);
    const double ceiling = 0.89;

    std::mt19937 random (static_cast<unsigned> (bits));
    auto input = keel::test::makeBandLimited (1, 48000, 48000.0, 20000.0, 0.95, random)[0];
    const auto output = run (dither, input, ceiling);

    for (std::size_t n = 0; n < input.size(); ++n)
    {
        const double y = output[n];
        REQUIRE (std::abs (y / lsb - std::round (y / lsb)) < 1.0e-6);
        REQUIRE (std::abs (y) <= ceiling);
        if (std::abs (input[n]) < ceiling - 4.0 * lsb)
            REQUIRE (std::abs (y - input[n]) <= keel::Dither::deviationFor (shape) * lsb + 1.0e-12);
    }
}

TEST_CASE ("TPDF dither is a steady hiss that keeps signals below one LSB", "[engine][dither]")
{
    keel::Dither dither;
    dither.setBits (16);
    const double lsb = keel::Dither::lsbFor (16);

    // On silence: TPDF (variance LSB^2/6) plus rounding (LSB^2/12) is LSB/2 RMS.
    const auto hiss = run (dither, std::vector<float> (480000, 0.0f));
    CHECK (std::abs (20.0 * std::log10 (rms (hiss) / (0.5 * lsb))) < 0.2);

    // A 1 kHz tone at a third of an LSB rounds away without dither; with it, it survives intact.
    std::vector<float> tone (480000);
    for (std::size_t n = 0; n < tone.size(); ++n)
        tone[n] = static_cast<float> (lsb / 3.0 * std::sin (2.0 * std::numbers::pi * 1000.0 * static_cast<double> (n) / 48000.0));
    const auto kept = run (dither, tone);
    CHECK (std::abs (amplitudeAt (kept, 48000.0, 1000.0) / (lsb / 3.0) - 1.0) < 0.05);
}

TEST_CASE ("Noise shaping moves the hiss away from the low and middle frequencies", "[engine][dither]")
{
    keel::Dither flat, shaped;
    flat.setBits (16);
    shaped.setBits (16);
    shaped.setShaping (true);

    const std::vector<float> silence (240000, 0.0f);
    const double flatLow = lowShare (run (flat, silence));
    const double shapedLow = lowShare (run (shaped, silence));
    CAPTURE (flatLow, shapedLow);
    CHECK (10.0 * std::log10 (shapedLow / flatLow) < -6.0);
}

TEST_CASE ("The hearing shape is designed per rate, keeps its feedback inside the limit and is minimum phase", "[engine][dither]")
{
    const double rate = GENERATE (22050.0, 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0);
    CAPTURE (rate);
    const auto h = keel::Dither::designHearingFilter (rate);

    // The error fed back is at most 1.5 LSB a sample, so this bounds the feedback:
    // the limit in process() never has to act on a designed filter.
    double sum = 0.0;
    for (double v : h)
        sum += std::abs (v);
    CAPTURE (sum);
    CHECK (1.5 * sum <= keel::Dither::hearingFeedbackLimitLsb);

    // Minimum phase (all zeros inside the unit circle): the log magnitude
    // averages to zero over the circle (Jensen), so the shaper adds no noise
    // power on a log-average; and it is not flat.
    double logMean = 0.0, lowest = 1.0e9, highest = -1.0e9;
    constexpr int points = 4096;
    for (int i = 0; i < points; ++i)
    {
        const double w = std::numbers::pi * (i + 0.5) / points;
        std::complex<double> response = 1.0;
        for (std::size_t k = 0; k < h.size(); ++k)
            response += h[k] * std::polar (1.0, -w * static_cast<double> (k + 1));
        const double db = 20.0 * std::log10 (std::abs (response));
        logMean += db / points;
        lowest = std::min (lowest, db);
        highest = std::max (highest, db);
    }
    CAPTURE (logMean, lowest, highest);
    CHECK (std::abs (logMean) < 0.05);
    CHECK (highest - lowest > 15.0);
}

TEST_CASE ("The hearing shape lowers the weighted noise floor more than the gentle one", "[engine][dither]")
{
    const double rate = GENERATE (44100.0, 48000.0, 96000.0);
    CAPTURE (rate);

    auto levels = [rate] (keel::Dither::Shape shape) {
        keel::Dither dither;
        dither.prepare (rate);
        dither.setBits (16);
        dither.setShape (shape);
        return keel::test::noiseLevels (run (dither, std::vector<float> (8 * keel::test::imdFftSize, 0.0f)), rate);
    };
    const auto flat = levels (keel::Dither::Shape::flat);
    const auto gentle = levels (keel::Dither::Shape::gentle);
    const auto hearing = levels (keel::Dither::Shape::hearing);
    CAPTURE (flat.itu468, gentle.itu468, hearing.itu468, flat.aWeighted, hearing.aWeighted, hearing.unweighted);

    CHECK (hearing.itu468 < flat.itu468 - 4.0);
    CHECK (hearing.itu468 < gentle.itu468 - 3.0);
}

TEST_CASE ("With the hearing shape, a tone under one LSB still survives", "[engine][dither]")
{
    keel::Dither dither;
    dither.prepare (48000.0);
    dither.setBits (16);
    dither.setShape (keel::Dither::Shape::hearing);
    const double lsb = keel::Dither::lsbFor (16);

    std::vector<float> tone (480000);
    for (std::size_t n = 0; n < tone.size(); ++n)
        tone[n] = static_cast<float> (lsb / 3.0 * std::sin (2.0 * std::numbers::pi * 1000.0 * static_cast<double> (n) / 48000.0));
    const auto kept = run (dither, tone);
    CHECK (std::abs (amplitudeAt (kept, 48000.0, 1000.0) / (lsb / 3.0) - 1.0) < 0.05);
}

TEST_CASE ("Gentle shaping is unchanged: identical output through setShaping and setShape", "[engine][dither]")
{
    keel::Dither a, b;
    a.setBits (16);
    a.setShaping (true);
    b.prepare (96000.0);
    b.setBits (16);
    b.setShape (keel::Dither::Shape::gentle);
    std::mt19937 random (3);
    auto input = keel::test::makeBandLimited (1, 20000, 48000.0, 20000.0, 0.9, random)[0];
    CHECK (run (a, input) == run (b, input));
}

TEST_CASE ("With dither on, the chain still never crosses the ceiling", "[engine][dither]")
{
    const int oversampling = GENERATE (1, 4);
    const int truePeak = GENERATE (0, 8);
    const int bits = GENERATE (16, 24);
    const int shape = GENERATE (0, 1);
    CAPTURE (oversampling, truePeak, bits, shape);
    const double ceiling = 0.89;

    keel::LimiterChain::Settings s;
    s.ceiling = ceiling;
    s.oversampling = oversampling;
    s.truePeak = truePeak > 0;
    s.truePeakFactor = std::max (truePeak, 4);
    s.ditherBits = bits;
    s.ditherShaping = true;
    s.ditherShape = shape;

    keel::LimiterChain chain;
    chain.prepare (44100.0, 2, 512, 0.005, 0.1);
    chain.setSettings (s);

    std::mt19937 random (static_cast<unsigned> (oversampling * 7 + truePeak + bits));
    auto buffer = keel::test::makeTorture (2, 100000, 44100.0, random);
    keel::test::runInBlocks (chain, buffer, random, 1024);
    CHECK (keel::test::samplePeak (buffer) <= static_cast<float> (ceiling));

    if (truePeak > 0)
    {
        keel::TruePeakInterpolator reference;
        reference.prepare (2, 32, keel::TruePeakStage::tapsPerPhase, keel::TruePeakStage::attenuationDb);
        float peak = 0.0f;
        for (std::size_t ch = 0; ch < 2; ++ch)
            for (float v : buffer[ch])
                peak = std::max (peak, reference.push (static_cast<int> (ch), v));
        CAPTURE (20.0 * std::log10 (peak / ceiling));
        CHECK (peak <= static_cast<float> (ceiling) * (1.0f + 1.0e-5f));
    }
}

TEST_CASE ("Dither allocates nothing", "[engine][dither][realtime]")
{
    const auto shape = GENERATE (keel::Dither::Shape::gentle, keel::Dither::Shape::hearing);
    keel::Dither dither;
    dither.setBits (16);
    dither.setShape (shape);
    std::vector<float> block (512, 0.25f);
    float* p[] = { block.data() };

    keel::test::AllocationCounter counter;
    for (int i = 0; i < 100; ++i)
        dither.process (p, 1, 512, 1.0);
    CHECK (counter.count() == 0);
}
