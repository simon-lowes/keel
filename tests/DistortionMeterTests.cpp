#include "AllocationCounter.h"
#include "DistortionMeter.h"
#include "ListenStage.h"
#include "Measurements.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <random>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace
{
    constexpr double rate = 48000.0;
    using Signal = std::vector<std::vector<float>>;

    Signal sine (int channels, int samples, double frequency, double amplitude)
    {
        Signal s (static_cast<std::size_t> (channels), std::vector<float> (static_cast<std::size_t> (samples)));
        for (auto& channel : s)
            for (int n = 0; n < samples; ++n)
                channel[static_cast<std::size_t> (n)] = static_cast<float> (amplitude * std::sin (2.0 * std::numbers::pi * frequency * n / rate));
        return s;
    }

    Signal map (const Signal& x, const std::function<float (float, std::size_t)>& f)
    {
        Signal y = x;
        for (auto& channel : y)
            for (std::size_t n = 0; n < channel.size(); ++n)
                channel[n] = f (channel[n], n);
        return y;
    }

    /** Runs reference and output through a meter in blocks of `block`. */
    void feed (keel::DistortionMeter& meter, const Signal& x, const Signal& y, int block)
    {
        const auto channels = static_cast<int> (x.size());
        std::vector<const float*> xp (x.size()), yp (y.size());
        const auto length = static_cast<int> (x[0].size());
        for (int start = 0; start < length; start += block)
        {
            const int n = std::min (block, length - start);
            for (std::size_t ch = 0; ch < x.size(); ++ch)
            {
                xp[ch] = x[ch].data() + start;
                yp[ch] = y[ch].data() + start;
            }
            meter.process (xp.data(), yp.data(), channels, n);
        }
    }

    keel::DistortionMeter prepared (int channels = 2)
    {
        keel::DistortionMeter meter;
        meter.prepare (rate, channels);
        return meter;
    }
}

TEST_CASE ("A pure gain reads at the arithmetic floor", "[distortion]")
{
    const auto x = sine (2, 48000, 997.0, 0.5);
    for (float gain : { 1.0f, 0.5f, 0.3162f, 1.9f })
    {
        auto meter = prepared();
        feed (meter, x, map (x, [gain] (float v, std::size_t) { return gain * v; }), 512);
        REQUIRE (meter.hasOverallReading());
        CHECK (meter.getOverallDb() < -140.0);
        CHECK (meter.getRecentDb() < -140.0);
    }
}

TEST_CASE ("The band limit is flat in the band and deep by the oversampling filters' edge", "[distortion]")
{
    for (double sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        keel::DistortionMeter meter;
        meter.prepare (sampleRate, 1);
        auto dbAt = [&] (double fraction) { return 20.0 * std::log10 (meter.bandMagnitudeAt (fraction * sampleRate)); };
        CHECK_THAT (dbAt (0.001), WithinAbs (0.0, 1.0e-9));
        CHECK (dbAt (0.30) > -0.01);
        CHECK (dbAt (0.25) > -0.0001);
        CHECK_THAT (dbAt (keel::DistortionMeter::bandEdge), WithinAbs (-3.0103, 0.001));
        CHECK (dbAt (0.4535) < -125.0);
    }
}

TEST_CASE ("Saturating a steady tone reads its THD+N", "[distortion]")
{
    // Whole periods per hop (1 kHz at 48 kHz) and per measurement. tanh's
    // harmonics die away long before the band limit, so full-band THD+N applies.
    const auto x = sine (2, 48000, 1000.0, 1.0);
    for (float drive : { 0.3f, 1.0f, 2.0f, 4.0f })
    {
        const auto y = map (x, [drive] (float v, std::size_t) { return std::tanh (drive * v) / drive; });
        auto meter = prepared();
        feed (meter, x, y, 480);
        const double thd = keel::test::thdPlusNoiseDb (y[0], 4800, rate, 1000.0); // after the band limit's start
        CHECK_THAT (meter.getOverallDb(), WithinAbs (thd, 0.01));
        CHECK_THAT (meter.getRecentDb(), WithinAbs (thd, 0.01));
    }
}

TEST_CASE ("Gain moving within a hop reads as the modulation it adds", "[distortion]")
{
    // y = (1 + m sin 2 pi 10 t) x: one modulation cycle per 100 ms hop, so the
    // residual is m sin(...) x and the reading is 20 log10 (m / sqrt 2).
    const auto x = sine (2, 96000, 2500.0, 0.5);
    for (double m : { 0.1, 0.01, 0.001 })
    {
        const auto y = map (x, [m] (float v, std::size_t n) { return static_cast<float> (v * (1.0 + m * std::sin (2.0 * std::numbers::pi * 10.0 * n / rate))); });
        auto meter = prepared();
        feed (meter, x, y, 256);
        CHECK_THAT (meter.getOverallDb(), WithinAbs (20.0 * std::log10 (m / std::sqrt (2.0)), 0.05));
    }
}

TEST_CASE ("Added noise reads at its level against the signal", "[distortion]")
{
    std::mt19937 random (7);
    std::normal_distribution<double> gauss (0.0, 1.0);
    const auto x = sine (2, 480000, 441.0, std::sqrt (2.0) * 0.1); // RMS 0.1
    // White noise: the band limit keeps the share of its power under |H|^2.
    double share = 0.0;
    {
        auto meter = prepared();
        constexpr int points = 100000;
        for (int k = 0; k < points; ++k)
            share += std::pow (meter.bandMagnitudeAt ((k + 0.5) * rate / 2.0 / points), 2.0) / points;
    }
    CHECK (share > 0.68);
    CHECK (share < 0.72);
    for (double noiseDb : { -40.0, -60.0, -80.0 })
    {
        const double sigma = 0.1 * std::pow (10.0, noiseDb / 20.0);
        const auto y = map (x, [&] (float v, std::size_t) { return static_cast<float> (v + sigma * gauss (random)); });
        auto meter = prepared();
        feed (meter, x, y, 1000);
        CHECK_THAT (meter.getOverallDb(), WithinAbs (noiseDb + 10.0 * std::log10 (share), 0.1));
    }
}

TEST_CASE ("Block size doesn't change the reading", "[distortion]")
{
    const auto x = sine (2, 30000, 777.0, 0.8);
    const auto y = map (x, [] (float v, std::size_t) { return std::tanh (2.0f * v) / 2.0f; });
    auto reference = prepared();
    feed (reference, x, y, 30000);
    for (int block : { 1, 7, 64, 4800, 4801 })
    {
        auto meter = prepared();
        feed (meter, x, y, block);
        CHECK_THAT (meter.getOverallDb(), WithinAbs (reference.getOverallDb(), 1.0e-9));
    }
}

TEST_CASE ("Silence and near-silence give no reading", "[distortion]")
{
    auto meter = prepared();
    feed (meter, sine (2, 48000, 1000.0, 0.0), sine (2, 48000, 1000.0, 0.0), 512);
    CHECK_FALSE (meter.hasOverallReading());
    CHECK_FALSE (meter.hasRecentReading());

    // -80 dBFS RMS output: below the -70 dBFS gate.
    const auto quiet = sine (2, 48000, 1000.0, std::sqrt (2.0) * 1.0e-4);
    feed (meter, quiet, map (quiet, [] (float v, std::size_t) { return std::clamp (v, -1.0e-4f, 1.0e-4f); }), 512);
    CHECK_FALSE (meter.hasOverallReading());

    // -60 dBFS: measured.
    const auto audible = sine (2, 48000, 1000.0, std::sqrt (2.0) * 1.0e-3);
    feed (meter, audible, map (audible, [] (float v, std::size_t) { return std::clamp (v, -1.0e-3f, 1.0e-3f); }), 512);
    CHECK (meter.hasOverallReading());
}

TEST_CASE ("Recent covers 400 ms; overall keeps everything until reset", "[distortion]")
{
    auto meter = prepared();
    const int hop = meter.getHopLength();
    const auto x = sine (2, 10 * hop, 1000.0, 1.0);
    const auto clipped = map (x, [] (float v, std::size_t) { return std::tanh (3.0f * v) / 3.0f; });
    feed (meter, x, clipped, 512);
    const double clippedDb = meter.getOverallDb();
    CHECK_THAT (meter.getRecentDb(), WithinAbs (clippedDb, 0.01));

    // Five clean hops (the first carries the band limit's memory of the change):
    // recent is clean, overall isn't.
    const auto clean = sine (2, 5 * hop, 1000.0, 1.0);
    feed (meter, clean, clean, 512);
    CHECK (meter.getRecentDb() < -140.0);
    CHECK (meter.getOverallDb() < clippedDb);
    CHECK (meter.getOverallDb() > clippedDb - 10.0);

    const auto one = sine (2, hop, 1000.0, 1.0);
    meter.resetOverall();
    CHECK_FALSE (meter.hasOverallReading());
    feed (meter, one, one, 512);
    CHECK (meter.getOverallDb() < -140.0);
}

TEST_CASE ("Paused samples don't count", "[distortion]")
{
    auto meter = prepared();
    const int hop = meter.getHopLength();
    const auto x = sine (2, 2 * hop, 1000.0, 0.5);
    feed (meter, x, x, 256);

    // A hop of misaligned output while paused.
    meter.pause (hop);
    const auto garbage = sine (2, hop, 333.0, 0.5);
    feed (meter, sine (2, hop, 1000.0, 0.5), garbage, 256);
    feed (meter, x, x, 256);
    CHECK (meter.getOverallDb() < -140.0);
}

namespace
{
    /** The readout as DistortionMeter.h defines it, one scalar filter per signal,
        one sample and one channel at a time: what the meter must match bit for bit. */
    class ScalarReadout
    {
    public:
        ScalarReadout (int channels, int hop)
            : hopLength (hop), state (static_cast<std::size_t> (channels))
        {
        }

        void process (const Signal& x, const Signal& y, int start, int n)
        {
            for (int t = start; t < start + n; ++t)
            {
                if (paused > 0)
                {
                    --paused;
                    continue;
                }
                for (std::size_t ch = 0; ch < state.size(); ++ch)
                {
                    auto& c = state[ch];
                    const double a = filter (c.xs, x[ch][static_cast<std::size_t> (t)]);
                    const double b = filter (c.ys, y[ch][static_cast<std::size_t> (t)]);
                    const double e = b - c.gain * a;
                    c.part[0] += a * a;
                    c.part[1] += e * e;
                    c.part[2] += e * a;
                    c.part[3] += b * b;
                }
                // The meter adds a block's partial sums to the hop's at each block
                // end; doing the same keeps the additions in the same order.
                if (++inHop == hopLength)
                {
                    flush();
                    finishHop();
                }
            }
            flush();
        }

        void pause (int samples)
        {
            for (auto& c : state)
            {
                c.sums = {};
                c.part = {};
                c.xs.fill (0.0);
                c.ys.fill (0.0);
            }
            inHop = 0;
            paused = std::max (paused, samples);
        }

        double recentDb() const { return keel::DistortionMeter::toDb (recentResidual, recentFit); }
        double overallDb() const { return keel::DistortionMeter::toDb (overallResidual, overallFit); }

    private:
        struct Channel
        {
            std::array<double, 4> sums {}, part {};
            double gain = 0.0;
            std::array<double, 2 * keel::DistortionMeter::bandSections> xs {}, ys {};
        };

        static double filter (std::array<double, 2 * keel::DistortionMeter::bandSections>& s, double v)
        {
            static const auto band = keel::DistortionMeter::bandLimit();
            for (std::size_t k = 0; k < band.size(); ++k)
            {
                const auto& q = band[k];
                const double out = q.b0 * v + s[2 * k];
                s[2 * k] = q.b1 * v - q.a1 * out + s[2 * k + 1];
                s[2 * k + 1] = q.b2 * v - q.a2 * out;
                v = out;
            }
            return v;
        }

        void flush()
        {
            for (auto& c : state)
            {
                for (std::size_t k = 0; k < 4; ++k)
                    c.sums[k] += c.part[k];
                c.part = {};
            }
        }

        void finishHop()
        {
            double residual = 0.0, fitted = 0.0, power = 0.0;
            for (auto& c : state)
            {
                const auto [xx, ee, ex, yy] = c.sums;
                if (xx > 0.0)
                {
                    const double delta = ex / xx;
                    const double gain = c.gain + delta;
                    fitted += gain * gain * xx;
                    residual += std::max (0.0, ee - ex * delta);
                    c.gain = gain;
                }
                else
                    residual += ee;
                power += yy;
                c.sums = {};
            }
            inHop = 0;
            if (power / (static_cast<double> (hopLength) * static_cast<double> (state.size())) < std::pow (10.0, keel::DistortionMeter::gateDb / 10.0))
                residual = fitted = 0.0;
            else
            {
                overallResidual += residual;
                overallFit += fitted;
            }
            hopResidual[write] = residual;
            hopFit[write] = fitted;
            write = (write + 1) % hopResidual.size();
            recentResidual = recentFit = 0.0;
            for (std::size_t h = 0; h < hopResidual.size(); ++h)
            {
                recentResidual += hopResidual[h];
                recentFit += hopFit[h];
            }
        }

        int hopLength, inHop = 0, paused = 0;
        std::vector<Channel> state;
        std::array<double, keel::DistortionMeter::recentHops> hopResidual {}, hopFit {};
        std::size_t write = 0;
        double recentResidual = 0.0, recentFit = 0.0, overallResidual = 0.0, overallFit = 0.0;
    };

    bool same (double a, double b) { return a == b || (std::isnan (a) && std::isnan (b)); }
}

TEST_CASE ("The readout matches a one-sample-at-a-time scalar filter bit for bit", "[distortion]")
{
    // The meter runs reference and output through the band limit side by side
    // and two channels at a time; each lane must round exactly as scalar code.
    std::mt19937 random (7);
    std::normal_distribution<double> gauss (0.0, 0.3);
    std::uniform_int_distribution<int> blockSize (1, 1500);
    for (int channels : { 1, 2, 3 })
    {
        const int length = 48000;
        Signal x (static_cast<std::size_t> (channels), std::vector<float> (static_cast<std::size_t> (length)));
        for (auto& channel : x)
            for (auto& v : channel)
                v = static_cast<float> (gauss (random));
        const auto y = map (x, [] (float v, std::size_t n) { return std::tanh (1.5f * v) * (0.6f + 0.1f * static_cast<float> (std::sin (0.001 * static_cast<double> (n)))); });

        keel::DistortionMeter meter;
        meter.prepare (rate, channels);
        ScalarReadout scalar (channels, meter.getHopLength());
        std::vector<const float*> xp (x.size()), yp (y.size());
        bool pausedOnce = false;
        for (int start = 0; start < length;)
        {
            const int n = std::min (blockSize (random), length - start);
            for (std::size_t ch = 0; ch < x.size(); ++ch)
            {
                xp[ch] = x[ch].data() + start;
                yp[ch] = y[ch].data() + start;
            }
            meter.process (xp.data(), yp.data(), channels, n);
            scalar.process (x, y, start, n);
            start += n;
            if (start > length / 2 && ! pausedOnce)
            {
                pausedOnce = true;
                meter.pause (777);
                scalar.pause (777);
            }
            CHECK (same (meter.getRecentDb(), scalar.recentDb()));
            CHECK (same (meter.getOverallDb(), scalar.overallDb()));
        }
        REQUIRE (meter.hasOverallReading());
        CHECK (meter.getOverallDb() > -40.0);
    }
}

TEST_CASE ("The distortion meter allocates nothing while running", "[distortion][realtime]")
{
    auto meter = prepared();
    const auto x = sine (2, 20000, 1000.0, 0.5);
    const auto y = map (x, [] (float v, std::size_t) { return std::tanh (3.0f * v); });
    const float* xp[] = { x[0].data(), x[1].data() };
    const float* yp[] = { y[0].data(), y[1].data() };
    keel::test::AllocationCounter counter;
    for (int round = 0; round < 2; ++round)
    {
        for (int start = 0; start + 500 <= 20000; start += 500)
        {
            const float* xs[] = { xp[0] + start, xp[1] + start };
            const float* ys[] = { yp[0] + start, yp[1] + start };
            meter.process (xs, ys, 2, 500);
        }
        meter.pause (100);
    }
    meter.resetOverall();
    CHECK (counter.count() == 0);
}

TEST_CASE ("The listen stage reads the master's distortion against its lined-up input", "[distortion][listen]")
{
    constexpr int block = 256, latency = 321;
    keel::ListenStage listen;
    listen.prepare (rate, 2, block, 2048);
    std::vector<std::vector<float>> audio (2, std::vector<float> (block)), line (2, std::vector<float> (latency + 1, 0.0f));
    std::vector<float*> pointers { audio[0].data(), audio[1].data() };
    std::size_t pos = 0;
    double phase = 0.0;
    keel::ListenStage::Settings settings;
    settings.mode = keel::ListenStage::Mode::delta; // listening doesn't change what's measured

    auto run = [&] (int blocks, float drive, int reportedLatency)
    {
        for (int b = 0; b < blocks; ++b)
        {
            for (int i = 0; i < block; ++i)
            {
                audio[0][static_cast<std::size_t> (i)] = audio[1][static_cast<std::size_t> (i)] = static_cast<float> (0.8 * std::sin (phase));
                phase += 2.0 * std::numbers::pi * 1000.0 / rate;
            }
            listen.captureDry (pointers.data(), 2, block);
            for (int i = 0; i < block; ++i)
            {
                for (std::size_t ch = 0; ch < 2; ++ch)
                {
                    line[ch][pos] = 0.5f * std::tanh (drive * audio[ch][static_cast<std::size_t> (i)]) / drive;
                    audio[ch][static_cast<std::size_t> (i)] = line[ch][(pos + 1) % line[ch].size()];
                }
                pos = (pos + 1) % line[0].size();
            }
            listen.render (pointers.data(), 2, block, reportedLatency, settings);
        }
    };

    run (400, 1.0e-4f, latency); // tanh at this drive is a gain to float precision
    CHECK (listen.getDistortionMeter().getOverallDb() < -130.0);

    listen.resetIntegrated();
    run (400, 3.0f, latency);
    const double thd = [&]
    {
        const auto x = sine (1, 48000, 1000.0, 0.8);
        return keel::test::thdPlusNoiseDb (map (x, [] (float v, std::size_t) { return std::tanh (3.0f * v) / 3.0f; })[0], 0, rate, 1000.0);
    }();
    CHECK_THAT (listen.getDistortionMeter().getRecentDb(), WithinAbs (thd, 0.01)); // the switch's hop has gone by

    // A wrong latency would read as heavy distortion; a change of latency is skipped over.
    listen.resetIntegrated();
    run (400, 1.0e-4f, latency + 5);
    CHECK (listen.getDistortionMeter().getOverallDb() > -20.0);
    listen.resetIntegrated();
    run (1, 1.0e-4f, latency); // the change back: paused, then aligned again
    run (400, 1.0e-4f, latency);
    CHECK (listen.getDistortionMeter().getOverallDb() < -130.0);
}
