#include "AllocationCounter.h"
#include "LimiterChain.h"
#include "PeakLimiter.h"
#include "SlowStage.h"
#include "TestSignals.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <numbers>

namespace
{
    keel::test::Buffer makeSine (int channels, int samples, double sampleRate, double frequency, double amplitude)
    {
        auto buffer = keel::test::makeBuffer (channels, samples);
        for (auto& channel : buffer)
            for (int n = 0; n < samples; ++n)
                channel[static_cast<std::size_t> (n)] = static_cast<float> (amplitude * std::sin (2.0 * std::numbers::pi * frequency * n / sampleRate));
        return buffer;
    }

    /** THD+N in dB: everything that isn't the fundamental (a least-squares fit of
        sine, cosine and DC at the known frequency), relative to the fundamental. */
    double thdPlusNoiseDb (const std::vector<float>& signal, std::size_t from, double sampleRate, double frequency)
    {
        double ss = 0, sc = 0, cc = 0, s1 = 0, c1 = 0, n = 0, ys = 0, yc = 0, y1 = 0;
        for (std::size_t i = from; i < signal.size(); ++i)
        {
            const double w = 2.0 * std::numbers::pi * frequency * static_cast<double> (i) / sampleRate;
            const double s = std::sin (w), c = std::cos (w), y = signal[i];
            ss += s * s; sc += s * c; cc += c * c; s1 += s; c1 += c; n += 1;
            ys += y * s; yc += y * c; y1 += y;
        }

        // Solve the 3x3 normal equations (Cramer's rule).
        const double m[3][3] = { { ss, sc, s1 }, { sc, cc, c1 }, { s1, c1, n } };
        const double r[3] = { ys, yc, y1 };
        auto det = [] (const double a[3][3])
        {
            return a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1])
                 - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0])
                 + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
        };
        const double d = det (m);
        double coefficients[3];
        for (int k = 0; k < 3; ++k)
        {
            double mk[3][3];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    mk[i][j] = j == k ? r[i] : m[i][j];
            coefficients[k] = det (mk) / d;
        }

        double fundamental = 0, residual = 0;
        for (std::size_t i = from; i < signal.size(); ++i)
        {
            const double w = 2.0 * std::numbers::pi * frequency * static_cast<double> (i) / sampleRate;
            const double fit = coefficients[0] * std::sin (w) + coefficients[1] * std::cos (w);
            fundamental += fit * fit;
            const double e = signal[i] - fit - coefficients[2];
            residual += e * e;
        }
        return 10.0 * std::log10 (residual / fundamental);
    }

    keel::LimiterChain::Settings chainSettings (double lowEndHold, int oversampling)
    {
        keel::LimiterChain::Settings s;
        s.ceiling = 0.89;
        s.attackSeconds = 0.0015;
        s.releaseSeconds = 0.05;
        s.lowEndHold = lowEndHold;
        s.oversampling = oversampling;
        s.truePeak = oversampling > 1;
        return s;
    }

    double limitedThd (double frequency, double lowEndHold, int oversampling)
    {
        const double sampleRate = 48000.0;
        keel::LimiterChain chain;
        chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
        chain.setSettings (chainSettings (lowEndHold, oversampling));

        // 6 dB into the limiter, steady state over the last second.
        auto buffer = makeSine (2, static_cast<int> (sampleRate * 3), sampleRate, frequency, 0.89 * 2.0);
        std::mt19937 random (5);
        keel::test::runInBlocks (chain, buffer, random, 512);
        return thdPlusNoiseDb (buffer[0], static_cast<std::size_t> (sampleRate * 2), sampleRate, frequency);
    }
}

TEST_CASE ("Low-end hold measurably lowers bass THD+N under limiting", "[engine][lowend]")
{
    const double frequency = GENERATE (40.0, 80.0);
    const int oversampling = GENERATE (1, 4);
    CAPTURE (frequency, oversampling);

    const double without = limitedThd (frequency, 0.0, oversampling);
    const double with = limitedThd (frequency, 1.0, oversampling);
    CAPTURE (without, with);
    UNSCOPED_INFO ("THD+N at " << frequency << " Hz, " << oversampling << "x, 6 dB GR: "
                               << without << " dB without hold, " << with << " dB with");

    // Done-when criterion for M3: at least 20 dB cleaner with the hold.
    CHECK (with < without - 20.0);
    CHECK (with < -60.0);
}

TEST_CASE ("Low-end hold leaves mid and high frequencies alone", "[engine][lowend]")
{
    const double frequency = GENERATE (1000.0, 5000.0);
    CAPTURE (frequency);

    const double without = limitedThd (frequency, 0.0, 1);
    const double with = limitedThd (frequency, 1.0, 1);
    CAPTURE (without, with);
    CHECK (std::abs (with - without) < 0.5);
}

TEST_CASE ("Low-end hold measures the bass period", "[engine][lowend]")
{
    const double frequency = GENERATE (30.0, 60.0, 120.0);
    const double sampleRate = GENERATE (44100.0, 96000.0);
    CAPTURE (frequency, sampleRate);

    keel::PeakLimiter limiter;
    limiter.prepare (sampleRate, 2, 0.005, 0.1);
    keel::PeakLimiter::Settings s;
    s.lowEndHold = 1.0;
    limiter.setSettings (s);

    auto buffer = makeSine (2, static_cast<int> (sampleRate), sampleRate, frequency, 0.5);
    std::mt19937 random (9);
    keel::test::runInBlocks (limiter, buffer, random, 256);

    const double expected = sampleRate / frequency;
    CHECK (std::abs (static_cast<double> (limiter.getBassPeriodSamples()) - expected) <= 0.01 * expected + 1.0);
    CHECK (std::abs (static_cast<double> (limiter.getCurrentHoldSamples()) - expected) <= 0.01 * expected + 1.0);

    // A treble tone alone: no bass, no hold.
    limiter.reset();
    auto treble = makeSine (2, static_cast<int> (sampleRate), sampleRate, 2000.0, 0.5);
    keel::test::runInBlocks (limiter, treble, random, 256);
    CHECK (limiter.getCurrentHoldSamples() == 0);
}

namespace
{
    /** Samples until the fast stage's gain is back within 0.1 dB of unity. */
    int recoverySamples (keel::PeakLimiter& limiter, double sampleRate)
    {
        float left = 0.1f, right = 0.1f;
        float* pointers[] = { &left, &right };
        for (int n = 0; n < static_cast<int> (sampleRate * 10); ++n)
        {
            left = right = 0.0f;
            limiter.process (pointers, 2, 1);
            if (limiter.getCurrentGain() > 0.9886f)
                return n;
        }
        return -1;
    }

    int recoveryAfter (bool sustained, double adaptivity)
    {
        const double sampleRate = 48000.0;
        keel::PeakLimiter limiter;
        limiter.prepare (sampleRate, 2, 0.005, 0.1);
        keel::PeakLimiter::Settings s;
        s.releaseSeconds = 0.05;
        s.releaseAdaptivity = adaptivity;
        limiter.setSettings (s);

        // Either two seconds of 6 dB reduction, or one 6 dB click.
        auto loud = sustained ? makeSine (2, static_cast<int> (sampleRate * 2), sampleRate, 1000.0, 2.0)
                              : keel::test::makeBuffer (2, 64);
        if (! sustained)
            loud[0][0] = loud[1][0] = 2.0f;
        std::mt19937 random (1);
        keel::test::runInBlocks (limiter, loud, random, 256);
        return recoverySamples (limiter, sampleRate);
    }
}

TEST_CASE ("Release slows down after sustained reduction, not after a click", "[engine][release]")
{
    const int clickFixed = recoveryAfter (false, 0.0);
    const int sustainedFixed = recoveryAfter (true, 0.0);
    const int clickAdaptive = recoveryAfter (false, 1.0);
    const int sustainedAdaptive = recoveryAfter (true, 1.0);
    CAPTURE (clickFixed, sustainedFixed, clickAdaptive, sustainedAdaptive);

    REQUIRE (clickFixed > 0);
    REQUIRE (sustainedAdaptive > 0);

    // Fixed release: the same recovery either way (to within the look-ahead).
    CHECK (std::abs (sustainedFixed - clickFixed) < 300);
    // Adaptive: a click still recovers fast, sustained limiting several times slower.
    CHECK (clickAdaptive < clickFixed * 1.2);
    CHECK (sustainedAdaptive > sustainedFixed * 3);
}

TEST_CASE ("Slow stage takes part of the reduction and lets go to exactly unity", "[engine][slow]")
{
    const double sampleRate = 48000.0;
    keel::SlowStage slow;
    slow.prepare (sampleRate);
    keel::SlowStage::Settings s;
    s.ceiling = 0.89;
    s.amount = 0.5;
    slow.setSettings (s);

    auto loud = makeSine (2, static_cast<int> (sampleRate), sampleRate, 500.0, 0.89 * 2.0);
    std::mt19937 random (4);
    keel::test::runInBlocks (slow, loud, random, 256);

    // Half of 6 dB, give or take the smoothing.
    const double reductionDb = -20.0 * std::log10 (slow.getCurrentGain());
    CAPTURE (reductionDb);
    CHECK (reductionDb > 2.5);
    CHECK (reductionDb < 3.5);

    // Below the ceiling it releases back to exactly 1 and then passes audio untouched.
    auto quiet = makeSine (2, static_cast<int> (sampleRate * 6), sampleRate, 500.0, 0.5);
    keel::test::runInBlocks (slow, quiet, random, 256);
    CHECK (slow.getCurrentGain() == 1.0f);

    const auto reference = makeSine (2, 4800, sampleRate, 500.0, 0.5);
    auto after = reference;
    keel::test::runInBlocks (slow, after, random, 256);
    CHECK (after == reference);
}

TEST_CASE ("Slow stage at zero amount is bit-exact pass-through", "[engine][slow]")
{
    keel::SlowStage slow;
    slow.prepare (44100.0);
    std::mt19937 random (8);
    const auto input = keel::test::makeTorture (2, 20000, 44100.0, random);
    auto output = input;
    keel::test::runInBlocks (slow, output, random, 512);
    CHECK (output == input);
    CHECK (slow.getCurrentGain() == 1.0f);
}

TEST_CASE ("The whole chain holds the ceiling with every M3 feature on", "[engine]")
{
    const int oversampling = GENERATE (1, 4);
    const int truePeak = GENERATE (0, 8);
    const double ride = GENERATE (0.0, 0.5, 1.0);
    CAPTURE (oversampling, truePeak, ride);

    const double sampleRate = 44100.0;
    const double ceiling = 0.89;
    keel::LimiterChain chain;
    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
    auto s = chainSettings (1.0, oversampling);
    s.truePeak = truePeak > 0;
    s.truePeakFactor = std::max (truePeak, 4);
    s.releaseAdaptivity = 1.0;
    s.ride = ride;
    chain.setSettings (s);

    std::mt19937 random (static_cast<unsigned> (oversampling * 7 + truePeak + static_cast<int> (ride * 10)));
    auto buffer = keel::test::makeTorture (2, 100000, sampleRate, random);
    // Plus bass under the torture, so the low-end hold is really working.
    const auto bass = makeSine (2, 100000, sampleRate, 55.0, 3.0);
    for (std::size_t ch = 0; ch < 2; ++ch)
        for (std::size_t n = 0; n < buffer[ch].size(); ++n)
            buffer[ch][n] += bass[ch][n];
    keel::test::appendSilence (buffer, 4000);
    keel::test::runInBlocks (chain, buffer, random, 1024);

    CHECK (keel::test::samplePeak (buffer) <= static_cast<float> (ceiling));
    CHECK (chain.getSafetyCatches() == 0);
}

TEST_CASE ("M3 features don't allocate while processing", "[engine]")
{
    keel::LimiterChain chain;
    chain.prepare (48000.0, 2, 512, 0.005, 0.1);
    auto s = chainSettings (1.0, 4);
    s.releaseAdaptivity = 0.7;
    s.ride = 0.6;

    std::mt19937 random (3);
    auto buffer = keel::test::makeTorture (2, 512, 48000.0, random);
    float* pointers[] = { buffer[0].data(), buffer[1].data() };

    keel::test::AllocationCounter counter;
    for (int i = 0; i < 20; ++i)
    {
        s.ride = 0.05 * i;
        s.lowEndHold = 0.05 * i;
        chain.setSettings (s);
        chain.process (pointers, 2, 512);
    }
    CHECK (counter.count() == 0);
}
