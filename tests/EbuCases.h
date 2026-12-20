#pragma once

// The minimum-requirements test cases of EBU Tech 3341 v4.0 (2023) and Tech 3342
// v4 (2023), generated here from their published descriptions
// (https://tech.ebu.ch/docs/tech/tech3341.pdf, https://tech.ebu.ch/docs/tech/tech3342.pdf),
// and Keel's LoudnessMeter run on them. Shared by the tests and tools/measure.
//
// Levels are per-channel peak levels (the documents' convention); tones are
// 1 kHz and in phase on every channel unless stated. Not generated: Tech 3341
// cases 7 and 8 and Tech 3342 cases 5 and 6, which are EBU's own programme
// recordings rather than signals defined in the text.

#include "LoudnessMeter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

namespace keel::test::ebu
{

using Channels = std::vector<std::vector<float>>;

/** A stretch of 1 kHz tone (or silence, at -infinity dBFS). */
struct Tone
{
    double seconds, dbfs;
};

inline constexpr double silence = -std::numeric_limits<double>::infinity();

/** Tone segments on `channels` channels, the sine's phase running on across segments. */
inline Channels tones (const std::vector<Tone>& segments, double sampleRate, int channels = 2, double frequency = 1000.0)
{
    std::vector<float> mono;
    long n = 0;
    for (const auto& segment : segments)
    {
        const double amplitude = std::isfinite (segment.dbfs) ? std::pow (10.0, segment.dbfs / 20.0) : 0.0;
        const auto length = std::lround (segment.seconds * sampleRate);
        for (long i = 0; i < length; ++i, ++n)
            mono.push_back (static_cast<float> (amplitude * std::sin (2.0 * std::numbers::pi * frequency * static_cast<double> (n) / sampleRate)));
    }
    return Channels (static_cast<std::size_t> (channels), mono);
}

/** Raised-cosine fade in and out over `seconds` at each end. */
inline void fade (Channels& x, double sampleRate, double seconds)
{
    const auto length = static_cast<std::size_t> (std::lround (seconds * sampleRate));
    for (auto& channel : x)
        for (std::size_t i = 0; i < length && i < channel.size() / 2; ++i)
        {
            const auto g = static_cast<float> (0.5 - 0.5 * std::cos (std::numbers::pi * static_cast<double> (i) / static_cast<double> (length)));
            channel[i] *= g;
            channel[channel.size() - 1 - i] *= g;
        }
}

/** Cases 15-19: a stereo sine at `fraction` of the rate, amplitude in full-scale units, 1 s, 10 ms fades. */
inline Channels truePeakSine (double sampleRate, double fraction, double amplitude, double phaseDegrees)
{
    std::vector<float> mono (static_cast<std::size_t> (std::lround (sampleRate)));
    for (std::size_t n = 0; n < mono.size(); ++n)
        mono[n] = static_cast<float> (amplitude * std::sin (2.0 * std::numbers::pi * fraction * static_cast<double> (n) + phaseDegrees * std::numbers::pi / 180.0));
    Channels x (2, mono);
    fade (x, sampleRate, 0.01);
    return x;
}

/** Cases 20-23: at four times the rate, a sine at a sixth of the base rate (0.5 full
    scale) with one period of a sine at a quarter of the base rate (amplitude 1.0)
    in its place, joined at zero crossings; low-pass filtered (Kaiser-windowed sinc,
    cut at 0.44 of the base rate, 511 taps), then every fourth sample kept from
    `offset`. Also returns the filtered signal's own peak at the four-times rate. */
inline Channels truePeakBurst (double sampleRate, int offset, double* peakAtFourTimes = nullptr)
{
    constexpr int periodLow = 24, periodBurst = 16; // at 4x: base rate / 6 and / 4
    std::vector<double> hi;
    const int cyclesBefore = static_cast<int> (0.5 * sampleRate * 4.0) / periodLow;
    for (int c = 0; c < cyclesBefore; ++c)
        for (int i = 0; i < periodLow; ++i)
            hi.push_back (0.5 * std::sin (2.0 * std::numbers::pi * i / periodLow));
    for (int i = 0; i < periodBurst; ++i)
        hi.push_back (std::sin (2.0 * std::numbers::pi * i / periodBurst));
    for (int c = 0; c < cyclesBefore; ++c)
        for (int i = 0; i < periodLow; ++i)
            hi.push_back (0.5 * std::sin (2.0 * std::numbers::pi * i / periodLow));

    // Kaiser-windowed sinc low-pass at 4x the rate.
    constexpr int taps = 511, half = taps / 2;
    const double cutoff = 0.44 / 4.0, beta = 9.0;
    auto besselI0 = [] (double v)
    {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 50; ++k)
        {
            term *= (v / (2.0 * k)) * (v / (2.0 * k));
            sum += term;
        }
        return sum;
    };
    std::vector<double> h (taps);
    double dc = 0.0;
    for (int k = 0; k < taps; ++k)
    {
        const double t = k - half;
        const double sinc = t == 0 ? 2.0 * cutoff : std::sin (2.0 * std::numbers::pi * cutoff * t) / (std::numbers::pi * t);
        const double r = t / half;
        h[static_cast<std::size_t> (k)] = sinc * besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / besselI0 (beta);
        dc += h[static_cast<std::size_t> (k)];
    }
    std::vector<double> filtered (hi.size(), 0.0);
    double peak = 0.0;
    for (std::size_t n = 0; n < hi.size(); ++n)
    {
        double sum = 0.0;
        for (int k = 0; k < taps; ++k)
        {
            const auto m = static_cast<long> (n) + half - k;
            if (m >= 0 && m < static_cast<long> (hi.size()))
                sum += h[static_cast<std::size_t> (k)] * hi[static_cast<std::size_t> (m)];
        }
        filtered[n] = sum / dc;
        peak = std::max (peak, std::abs (filtered[n]));
    }
    if (peakAtFourTimes != nullptr)
        *peakAtFourTimes = 20.0 * std::log10 (peak);

    std::vector<float> mono;
    for (std::size_t n = static_cast<std::size_t> (offset); n < filtered.size(); n += 4)
        mono.push_back (static_cast<float> (filtered[n]));
    Channels x (2, mono);
    fade (x, sampleRate, 0.01);
    return x;
}

//==============================================================================
/** Runs a meter over a signal in pieces of `piece` samples, calling `after` (meter, samples done) after each. */
template <typename After>
void run (LoudnessMeter& meter, const Channels& x, std::size_t piece, After&& after)
{
    std::vector<const float*> p (x.size());
    const auto length = x.front().size();
    for (std::size_t start = 0; start < length; start += piece)
    {
        const auto n = std::min (piece, length - start);
        for (std::size_t c = 0; c < x.size(); ++c)
            p[c] = x[c].data() + start;
        meter.process (p.data(), static_cast<int> (x.size()), static_cast<int> (n));
        after (meter, start + n);
    }
}

/** One case: what was read, what was expected, and whether it passed. For cases
    with several readings (constant readings, successive maxima, one file per
    offset) `measured` is the reading furthest from expectation. `hopOnly` is what
    the same case reads from the 100 ms updates alone (maxima cases only; NaN otherwise). */
struct Result
{
    std::string standard, caseNumber, signal, reading;
    double expected = 0.0, measured = 0.0, below = 0.1, above = 0.1;
    double hopOnly = std::numeric_limits<double>::quiet_NaN();
    std::string unit = "LUFS";
    bool passed() const noexcept { return measured >= expected - below && measured <= expected + above; }
};

namespace detail
{
    inline LoudnessMeter makeMeter (double sampleRate, int channels)
    {
        LoudnessMeter meter;
        meter.prepare (sampleRate, channels);
        return meter;
    }

    /** Of several (expected, measured) pairs, the one furthest out. */
    struct Worst
    {
        double expected = 0.0, measured = 0.0, error = -1.0;
        void add (double e, double m)
        {
            const double d = std::isfinite (m) ? std::abs (m - e) : 1.0e9;
            if (d > error)
            {
                error = d;
                expected = e;
                measured = m;
            }
        }
    };
}

/** Every generated case at a sample rate. */
inline std::vector<Result> runAll (double sampleRate)
{
    using detail::makeMeter;
    std::vector<Result> results;
    const auto hop = static_cast<std::size_t> (std::lround (0.1 * sampleRate));

    auto finalReading = [&] (const std::string& number, const std::string& signal, const std::vector<Tone>& segments,
                             const std::string& reading, double expected, auto getter)
    {
        auto meter = makeMeter (sampleRate, 2);
        run (meter, tones (segments, sampleRate), 4096, [] (auto&, auto) {});
        results.push_back ({ "3341", number, signal, reading, expected, getter (meter) });
    };
    auto momentary = [] (const LoudnessMeter& m) { return m.getMomentary(); };
    auto shortTerm = [] (const LoudnessMeter& m) { return m.getShortTerm(); };
    auto integrated = [] (const LoudnessMeter& m) { return m.getIntegrated(); };

    finalReading ("1", "−23 dBFS, 20 s", { { 20.0, -23.0 } }, "M", -23.0, momentary);
    finalReading ("1", "−23 dBFS, 20 s", { { 20.0, -23.0 } }, "S", -23.0, shortTerm);
    finalReading ("1", "−23 dBFS, 20 s", { { 20.0, -23.0 } }, "I", -23.0, integrated);
    finalReading ("2", "−33 dBFS, 20 s", { { 20.0, -33.0 } }, "M", -33.0, momentary);
    finalReading ("2", "−33 dBFS, 20 s", { { 20.0, -33.0 } }, "S", -33.0, shortTerm);
    finalReading ("2", "−33 dBFS, 20 s", { { 20.0, -33.0 } }, "I", -33.0, integrated);
    finalReading ("3", "−36 / −23 / −36 dBFS, 10 / 60 / 10 s", { { 10.0, -36.0 }, { 60.0, -23.0 }, { 10.0, -36.0 } }, "I", -23.0, integrated);
    finalReading ("4", "−72 / −36 / −23 / −36 / −72 dBFS, 10 / 10 / 60 / 10 / 10 s",
                  { { 10.0, -72.0 }, { 10.0, -36.0 }, { 60.0, -23.0 }, { 10.0, -36.0 }, { 10.0, -72.0 } }, "I", -23.0, integrated);
    finalReading ("5", "−26 / −20 / −26 dBFS, 20 / 20.1 / 20 s", { { 20.0, -26.0 }, { 20.1, -20.0 }, { 20.0, -26.0 } }, "I", -23.0, integrated);

    {
        // Case 6: 5.0, L and R -28, C -24, Ls and Rs -30 dBFS; surrounds weighted 1.41.
        const double levels[] = { -28.0, -28.0, -24.0, -30.0, -30.0 };
        Channels x;
        for (const double level : levels)
            x.push_back (tones ({ { 20.0, level } }, sampleRate, 1).front());
        auto meter = makeMeter (sampleRate, 5);
        meter.setChannelWeight (3, 1.41);
        meter.setChannelWeight (4, 1.41);
        run (meter, x, 4096, [] (auto&, auto) {});
        results.push_back ({ "3341", "6", "5.0: L, R −28, C −24, Ls, Rs −30 dBFS, 20 s", "I", -23.0, meter.getIntegrated() });
    }

    auto constantReading = [&] (const std::string& number, const std::string& signal, const std::vector<Tone>& cycle, int repeats,
                                double settleSeconds, const std::string& reading, auto getter)
    {
        std::vector<Tone> segments;
        for (int r = 0; r < repeats; ++r)
            segments.insert (segments.end(), cycle.begin(), cycle.end());
        auto meter = makeMeter (sampleRate, 2);
        detail::Worst worst;
        run (meter, tones (segments, sampleRate), hop, [&] (const LoudnessMeter& m, std::size_t done)
        {
            if (static_cast<double> (done) / sampleRate > settleSeconds + 1.0e-9)
                worst.add (-23.0, getter (m));
        });
        results.push_back ({ "3341", number, signal, reading + ", every update", -23.0, worst.measured });
    };
    constantReading ("9", "−20 / −30 dBFS, 1.34 / 1.66 s, ×5", { { 1.34, -20.0 }, { 1.66, -30.0 } }, 5, 3.0, "S", shortTerm);
    constantReading ("12", "−20 / −30 dBFS, 0.18 / 0.22 s, ×25", { { 0.18, -20.0 }, { 0.22, -30.0 } }, 25, 1.0, "M", momentary);

    // Cases 10 and 13: one file per offset, the meter reset for each; maximum reading.
    auto perFile = [&] (const std::string& number, const std::string& signal, double offsetStep, double toneSeconds, bool shortWindow)
    {
        detail::Worst worst, hopWorst;
        for (int i = 0; i < 20; ++i)
        {
            auto meter = makeMeter (sampleRate, 2);
            double hopMax = silence;
            run (meter, tones ({ { i * offsetStep, silence }, { toneSeconds, -23.0 }, { 1.0, silence } }, sampleRate), hop,
                 [&] (const LoudnessMeter& m, std::size_t) { hopMax = std::max (hopMax, shortWindow ? m.getShortTerm() : m.getMomentary()); });
            worst.add (-23.0, shortWindow ? meter.getMaxShortTerm() : meter.getMaxMomentary());
            hopWorst.add (-23.0, hopMax);
        }
        Result r { "3341", number, signal, shortWindow ? "max S, each of 20" : "max M, each of 20", -23.0, worst.measured };
        r.hopOnly = hopWorst.measured;
        results.push_back (r);
    };
    perFile ("10", "i × 0.15 s silence, 3 s at −23 dBFS, 1 s silence (i = 0…19)", 0.15, 3.0, true);
    perFile ("13", "i × 20 ms silence, 0.4 s at −23 dBFS, 1 s silence (i = 0…19)", 0.02, 0.4, false);

    // Cases 11 and 14: one signal; the maximum read after each tone, rising 1 dB a tone.
    auto successive = [&] (const std::string& number, const std::string& signal, double offsetStep, double toneSeconds, bool shortWindow)
    {
        std::vector<Tone> segments;
        std::vector<std::size_t> ends;
        double t = 0.0;
        for (int i = 0; i < 20; ++i)
        {
            segments.push_back ({ i * offsetStep, silence });
            segments.push_back ({ toneSeconds, -38.0 + i });
            segments.push_back ({ toneSeconds - i * offsetStep, silence });
            t += 2.0 * toneSeconds;
            ends.push_back (static_cast<std::size_t> (std::lround (t * sampleRate)));
        }
        const auto x = tones (segments, sampleRate);
        auto meter = makeMeter (sampleRate, 2);
        detail::Worst worst, hopWorst;
        double hopMax = silence;
        std::size_t next = 0;
        // Pieces of 10 samples: fine enough to read each segment's end to within 0.25 ms.
        run (meter, x, 10, [&] (const LoudnessMeter& m, std::size_t done)
        {
            if (done % hop == 0)
                hopMax = std::max (hopMax, shortWindow ? m.getShortTerm() : m.getMomentary());
            if (next < ends.size() && done + 10 > ends[next])
            {
                const double expected = -38.0 + static_cast<double> (next);
                worst.add (expected, shortWindow ? m.getMaxShortTerm() : m.getMaxMomentary());
                hopWorst.add (expected, hopMax);
                ++next;
            }
        });
        Result r { "3341", number, signal, shortWindow ? "max S after each tone" : "max M after each tone", worst.expected, worst.measured };
        r.hopOnly = hopWorst.measured - hopWorst.expected + worst.expected;
        results.push_back (r);
    };
    successive ("11", "i × 0.15 s silence, 3 s at −38 + i dBFS, (3 − 0.15 i) s silence", 0.15, 3.0, true);
    successive ("14", "i × 20 ms silence, 0.4 s at −38 + i dBFS, (0.4 − 0.02 i) s silence", 0.02, 0.4, false);

    // True peak, tolerance +0.2 / -0.4 dB.
    auto truePeak = [&] (const std::string& number, const std::string& signal, const Channels& x, double expected)
    {
        auto meter = makeMeter (sampleRate, 2);
        run (meter, x, 4096, [] (auto&, auto) {});
        Result r { "3341", number, signal, "true peak", expected, meter.getTruePeakDb(), 0.4, 0.2 };
        r.unit = "dBTP";
        results.push_back (r);
    };
    truePeak ("15", "fs/4 sine, 0.5 FS, 0°", truePeakSine (sampleRate, 0.25, 0.5, 0.0), -6.0);
    truePeak ("16", "fs/4 sine, 0.5 FS, 45°", truePeakSine (sampleRate, 0.25, 0.5, 45.0), -6.0);
    truePeak ("17", "fs/6 sine, 0.5 FS, 60°", truePeakSine (sampleRate, 1.0 / 6.0, 0.5, 60.0), -6.0);
    truePeak ("18", "fs/8 sine, 0.5 FS, 67.5°", truePeakSine (sampleRate, 0.125, 0.5, 67.5), -6.0);
    truePeak ("19", "fs/4 sine, 1.41 FS, 45°", truePeakSine (sampleRate, 0.25, 1.41, 45.0), 3.0);
    for (int offset = 0; offset < 4; ++offset)
        truePeak (std::to_string (20 + offset), "fs/6 sine with one fs/4 period at 1.0 FS, made at 4 fs, offset " + std::to_string (offset),
                  truePeakBurst (sampleRate, offset), 0.0);

    // Tech 3342: loudness range, tolerance 1 LU.
    auto range = [&] (const std::string& number, const std::string& signal, const std::vector<Tone>& segments, double expected)
    {
        auto meter = makeMeter (sampleRate, 2);
        run (meter, tones (segments, sampleRate), 4096, [] (auto&, auto) {});
        Result r { "3342", number, signal, "LRA", expected, meter.getLoudnessRange(), 1.0, 1.0 };
        r.unit = "LU";
        results.push_back (r);
    };
    range ("1", "−20 then −30 dBFS, 20 s each", { { 20.0, -20.0 }, { 20.0, -30.0 } }, 10.0);
    range ("2", "−20 then −15 dBFS, 20 s each", { { 20.0, -20.0 }, { 20.0, -15.0 } }, 5.0);
    range ("3", "−40 then −20 dBFS, 20 s each", { { 20.0, -40.0 }, { 20.0, -20.0 } }, 20.0);
    range ("4", "−50 / −35 / −20 / −35 / −50 dBFS, 20 s each",
           { { 20.0, -50.0 }, { 20.0, -35.0 }, { 20.0, -20.0 }, { 20.0, -35.0 }, { 20.0, -50.0 } }, 15.0);

    return results;
}

} // namespace keel::test::ebu
