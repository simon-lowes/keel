// Keel's published measurements: runs the engine through the checks in
// docs/PLAN.md ("Testing") and writes them as Markdown. Exits non-zero if a
// guarantee fails, so CI can't publish a broken report.
//
//   keel_measure [output.md] [quick]
//   keel_measure --audio=DIR   (writes WAV pairs for tools/measure/visqol_section.py)

#include "AimSimulation.h"
#include "DcFilter.h"
#include "DeliverySpec.h"
#include "DistortionMeter.h"
#include "EbuCases.h"
#include "LimiterChain.h"
#include "LoudnessMeter.h"
#include "Measurements.h"
#include "QualityMeasures.h"
#include "TestSignals.h"
#include "TruePeakInterpolator.h"

#include <cmath>
#include <cstdio>
#include <chrono>
#include <ctime>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <algorithm>
#include <vector>

namespace
{
    using keel::LimiterChain;
    using keel::test::Buffer;

    bool failed = false;
    std::ostringstream out;

    std::string fixed (double value, int places)
    {
        char text[64];
        std::snprintf (text, sizeof (text), "%.*f", places, value);
        std::string s (text);
        if (s.rfind ("-", 0) == 0)
            s = "−" + s.substr (1); // a real minus sign
        if (s == "−0" || s == "−0.0" || s == "−0.00" || s == "−0.000")
            s = s.substr (3);
        return s;
    }

    std::string db (double linear, int places = 2)
    {
        return linear > 0.0 ? fixed (20.0 * std::log10 (linear), places) : "−∞";
    }

    void check (bool ok, const std::string& what)
    {
        if (! ok)
        {
            failed = true;
            std::cerr << "FAILED: " << what << "\n";
        }
    }

    float truePeakOf (const Buffer& buffer, int factor)
    {
        keel::TruePeakInterpolator reference;
        reference.prepare (static_cast<int> (buffer.size()), factor, keel::TruePeakStage::tapsPerPhase, keel::TruePeakStage::attenuationDb);
        float peak = 0.0f;
        for (std::size_t ch = 0; ch < buffer.size(); ++ch)
        {
            for (float s : buffer[ch])
                peak = std::max (peak, reference.push (static_cast<int> (ch), s));
            for (int n = 0; n < keel::TruePeakStage::tapsPerPhase; ++n)
                peak = std::max (peak, reference.push (static_cast<int> (ch), 0.0f));
        }
        return peak;
    }

    LimiterChain::Settings mode (int oversampling, int truePeak)
    {
        LimiterChain::Settings s;
        s.ceiling = std::pow (10.0, -1.0 / 20.0);
        s.oversampling = oversampling;
        s.truePeak = truePeak > 0;
        s.truePeakFactor = truePeak > 0 ? truePeak : 8;
        return s;
    }

    std::string modeName (const LimiterChain::Settings& s)
    {
        std::string name = s.oversampling > 1 ? std::to_string (s.oversampling) + "× oversampling" : "No oversampling";
        name += s.truePeak ? ", true peak " + std::to_string (s.truePeakFactor) + "×" : ", sample peak";
        if (s.ditherBits > 0)
            name += ", " + std::to_string (s.ditherBits) + "-bit dither";
        if (s.finePeaks)
            name += ", fine peaks";
        if (s.truePeak && s.tightTruePeak)
            name += ", tight";
        if (s.dcFilter)
            name += ", DC filter";
        if (s.lookaheadSeconds > 0.0)
            name += ", lookahead " + fixed (1000.0 * s.lookaheadSeconds, 1) + " ms";
        if (s.clipBalance > 0.0)
            name += ", clipper " + fixed (100.0 * s.clipBalance, 0) + " % (knee " + fixed (100.0 * s.clipKnee, 0) + " %)";
        if (s.exactClip)
            name += ", exact clip";
        if (s.steadyLink > 0.0)
            name += ", stereo link " + fixed (100.0 * s.stereoLink, 0) + " %, steady link " + fixed (100.0 * s.steadyLink, 0) + " %";
        return name;
    }

    LimiterChain::Settings styleSettings (const std::string& style);
    void runWithKey (LimiterChain& chain, Buffer& audio, const Buffer* key);

    //==========================================================================
    void ceilingSection (double seconds)
    {
        out << "## Ceiling\n\n"
            << "Torture material (noise, impulses, square bursts, sines up to and at Nyquist, up to +30 dB over full scale) "
            << "at 44.1 kHz, " << fixed (seconds, 0) << " s per mode, ceiling −1 dB. Peaks are relative to the ceiling; "
            << "true peak is measured on a 32× grid, finer than any detector Keel uses. An over is any value above the ceiling "
            << "(true peak: by more than 0.0001 dB, the reference interpolator's own accuracy).\n\n"
            << "| Mode | Max sample peak (dB) | Sample overs | Max true peak (dB) | True-peak overs |\n|---|---|---|---|---|\n";

        std::vector<LimiterChain::Settings> modes;
        for (int os : { 1, 2, 4, 8, 16, 32 })
            for (int tp : { 0, 4, 8, 16 })
                modes.push_back (mode (os, tp));
        for (int bits : { 16, 24 })
        {
            auto s = mode (4, 8);
            s.ditherBits = bits;
            s.ditherShaping = true;
            modes.push_back (s);
        }
        for (int os : { 1, 4, 16 })
        {
            auto s = mode (os, 8);
            s.finePeaks = true;
            modes.push_back (s);
        }
        // Tight true peak (new option): every oversampling factor and detector grid,
        // dither and fine peaks with it.
        for (int os : { 1, 2, 4, 8, 16, 32 })
            for (int tp : { 4, 8, 16 })
            {
                auto s = mode (os, tp);
                s.tightTruePeak = true;
                modes.push_back (s);
            }
        for (int bits : { 16, 24 })
        {
            auto s = mode (4, 8);
            s.ditherBits = bits;
            s.ditherShaping = true;
            s.tightTruePeak = true;
            modes.push_back (s);
        }
        {
            auto s = mode (4, 8);
            s.finePeaks = true;
            s.tightTruePeak = true;
            modes.push_back (s);
        }
        // DC filter (new option) in front of each kind of safety stage.
        for (int os : { 1, 4, 32 })
            for (int tp : { 0, 8 })
            {
                auto s = mode (os, tp);
                s.dcFilter = true;
                modes.push_back (s);
            }
        // The Rounded style (its clipper takes most of the peaks) at its own timing.
        for (int os : { 1, 4, 32 })
            for (int tp : { 0, 8 })
            {
                auto s = styleSettings ("Rounded");
                s.oversampling = os;
                s.truePeak = tp > 0;
                modes.push_back (s);
            }
        // Exact clip (new option) where it changes the output: Rounded at 8× and 16×.
        for (int os : { 8, 16 })
            for (int tp : { 0, 8 })
            {
                auto s = styleSettings ("Rounded");
                s.oversampling = os;
                s.truePeak = tp > 0;
                s.exactClip = true;
                modes.push_back (s);
            }

        // A shorter look-ahead (new Lookahead control) with each kind of safety stage, down to
        // the control's shortest, where Clear's 1.5 ms attack is capped to fit.
        for (double lookahead : { 0.0001, 0.0015 })
            for (int os : { 1, 4, 32 })
                for (int tp : { 0, 8 })
                {
                    auto s = styleSettings ("Clear");
                    s.oversampling = os;
                    s.truePeak = tp > 0;
                    s.lookaheadSeconds = lookahead;
                    modes.push_back (s);
                }

        // Steady link (new option) with Wide's unlinked stages, and fully unlinked.
        for (double stereo : { 0.5, 0.0 })
            for (int os : { 1, 4, 32 })
                for (int tp : { 0, 8 })
                {
                    auto s = styleSettings ("Wide");
                    s.oversampling = os;
                    s.truePeak = tp > 0;
                    s.stereoLink = stereo;
                    s.steadyLink = 1.0;
                    modes.push_back (s);
                }

        const double sampleRate = 44100.0;
        for (const auto& s : modes)
        {
            LimiterChain chain;
            chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
            chain.setSettings (s);

            std::mt19937 random (static_cast<unsigned> (s.oversampling * 131 + s.truePeakFactor * 7 + s.truePeak + s.ditherBits));
            auto buffer = keel::test::makeTorture (2, static_cast<int> (seconds * sampleRate), sampleRate, random);
            keel::test::appendSilence (buffer, 4000);
            keel::test::runInBlocks (chain, buffer, random, 1024);

            const auto ceiling = static_cast<float> (s.ceiling);
            long overs = 0;
            float peak = 0.0f;
            for (const auto& channel : buffer)
                for (float v : channel)
                {
                    peak = std::max (peak, std::abs (v));
                    overs += std::abs (v) > ceiling ? 1 : 0;
                }

            out << "| " << modeName (s) << " | " << db (peak / ceiling, 3) << " | " << overs << " | ";
            check (overs == 0, "sample overs in " + modeName (s));

            if (s.truePeak)
            {
                // Count true-peak overs on the 32x grid.
                keel::TruePeakInterpolator reference;
                reference.prepare (2, 32, keel::TruePeakStage::tapsPerPhase, keel::TruePeakStage::attenuationDb);
                long tpOvers = 0;
                float tp = 0.0f;
                float grid[32];
                for (std::size_t ch = 0; ch < 2; ++ch)
                    for (float v : buffer[ch])
                    {
                        reference.push (static_cast<int> (ch), v, grid);
                        for (float g : grid)
                        {
                            tp = std::max (tp, std::abs (g));
                            tpOvers += std::abs (g) > ceiling * 1.0000115f ? 1 : 0;
                        }
                    }
                out << db (tp / ceiling, 3) << " | " << tpOvers << " |\n";
                check (tpOvers == 0, "true-peak overs in " + modeName (s));
            }
            else
            {
                out << "(" << db (truePeakOf (buffer, 32) / ceiling, 2) << ", not guaranteed) | n/a |\n";
            }
        }
        out << "\n";
    }

    //==========================================================================
    void latencySection()
    {
        out << "## Latency and null\n\n"
            << "Noise 6 dB under the ceiling (so nothing is limited). *Measured* is the delay at which output best matches "
            << "input; the null is the largest difference there. Keel reports the measured figure to the host exactly.\n\n"
            << "| Mode | Reported (samples) | Measured (samples) | At 44.1 kHz | At 96 kHz | Null (dBFS) |\n|---|---|---|---|---|---|\n";

        std::vector<LimiterChain::Settings> modes;
        for (int os : { 1, 2, 4, 8, 16, 32 })
            for (int tp : { 0, 8 })
                modes.push_back (mode (os, tp));
        modes.push_back (mode (4, 8));
        modes.back().finePeaks = true;
        for (double lookahead : { 0.0001, 0.0015, 0.003 })
            for (int os : { 1, 4 })
            {
                modes.push_back (mode (os, 8));
                modes.back().lookaheadSeconds = lookahead;
            }

        for (const auto& s : modes)
            {
                const double sampleRate = 44100.0;
                LimiterChain chain;
                chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
                chain.setSettings (s);

                std::mt19937 random (17);
                auto input = keel::test::makeBandLimited (2, 30000, sampleRate, 15000.0, 0.5 * s.ceiling, random);
                auto output = input;
                keel::test::appendSilence (output, 3000);
                keel::test::runInBlocks (chain, output, random, 777);

                const int reported = chain.getLatencySamples();
                int best = 0;
                double bestError = 1.0e30;
                for (int d = 0; d < reported + 200; ++d)
                {
                    double worst = 0.0;
                    for (std::size_t ch = 0; ch < 2; ++ch)
                        for (std::size_t n = 2000; n + 2000 < input[ch].size(); ++n) // away from both ends, where filters see the edges
                            worst = std::max (worst, static_cast<double> (std::abs (output[ch][n + static_cast<std::size_t> (d)] - input[ch][n])));
                    if (worst < bestError)
                    {
                        bestError = worst;
                        best = d;
                    }
                }

                LimiterChain at96;
                at96.prepare (96000.0, 2, 512, 0.005, 0.1);
                at96.setSettings (s);

                out << "| " << modeName (s) << " | " << reported << " | " << best << " | "
                    << fixed (1000.0 * reported / sampleRate, 2) << " ms | " << fixed (1000.0 * at96.getLatencySamples() / 96000.0, 2)
                    << " ms | " << db (bestError, 1) << " |\n";
                check (best == reported, "latency mismatch in " + modeName (s));
                check (bestError < std::pow (10.0, -120.0 / 20.0), "null above −120 dBFS in " + modeName (s));
            }
        out << "\n";
    }

    //==========================================================================
    double limitedThd (double frequency, double lowEndHold)
    {
        const double sampleRate = 48000.0;
        auto s = mode (1, 0);
        s.ceiling = 0.89;
        s.lowEndHold = lowEndHold;
        LimiterChain chain;
        chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
        chain.setSettings (s);

        auto buffer = keel::test::makeSine (2, static_cast<int> (sampleRate * 3), sampleRate, frequency, 0.89 * 2.0);
        std::mt19937 random (5);
        keel::test::runInBlocks (chain, buffer, random, 512);
        return keel::test::thdPlusNoiseDb (buffer[0], static_cast<std::size_t> (sampleRate * 2), sampleRate, frequency);
    }

    void lowEndSection()
    {
        out << "## Low-end hold\n\n"
            << "THD+N of a sine driven 6 dB into the limiter (48 kHz, no oversampling, defaults otherwise), "
            << "steady state. Low-end hold keeps the gain still across each bass cycle instead of bending the waveform.\n\n"
            << "| Frequency | Hold off | Hold on (default) | Improvement |\n|---|---|---|---|\n";
        for (double f : { 40.0, 80.0, 160.0, 1000.0 })
        {
            const double off = limitedThd (f, 0.0), on = limitedThd (f, 1.0);
            out << "| " << fixed (f, 0) << " Hz | " << fixed (off, 1) << " dB | " << fixed (on, 1) << " dB | " << fixed (off - on, 1) << " dB |\n";
            if (f <= 80.0)
                check (on < off - 20.0, "low-end hold improvement at " + fixed (f, 0) + " Hz");
        }
        out << "\n";
    }

    //==========================================================================
    // Settings as Keel ships: 4x oversampling, true peak 8x, ceiling −1 dB and the
    // first style, Clear. Style values mirror source/plugin/Styles.cpp in engine units
    // (macros at zero); keep the two in step, since styles are never retuned once shipped.
    LimiterChain::Settings styleSettings (const std::string& style)
    {
        LimiterChain::Settings s = mode (4, 8);
        s.lowEndHold = 1.0;
        auto set = [&s] (double attackMs, double holdMs, double releaseMs, double adapt, double ride, double lowDb, double stereo, double ms, double clip, double knee)
        {
            s.attackSeconds = attackMs / 1000.0;
            s.holdSeconds = holdMs / 1000.0;
            s.releaseSeconds = releaseMs / 1000.0;
            s.releaseAdaptivity = adapt;
            s.ride = ride;
            s.lowWeight = std::pow (10.0, lowDb / 20.0);
            s.stereoLink = stereo;
            s.msLink = ms;
            s.clipBalance = clip;
            s.clipKnee = knee;
        };
        if (style == "Dense")            set (2.5, 2.0, 25.0, 0.7, 0.4, 0.0, 1.0, 1.0, 0.15, 0.4);
        else if (style == "Punch")       set (0.6, 5.0, 150.0, 0.4, 0.0, 0.0, 1.0, 1.0, 0.25, 0.2);
        else if (style == "Steady Bass") set (2.0, 5.0, 80.0, 0.6, 0.2, -6.0, 1.0, 1.0, 0.0, 0.3);
        else if (style == "Forward")     set (1.0, 0.0, 40.0, 0.5, 0.0, 0.0, 1.0, 1.0, 0.5, 0.1);
        else if (style == "Wide")        set (1.5, 0.0, 60.0, 0.5, 0.1, 0.0, 0.5, 0.6, 0.0, 0.3);
        else if (style == "Rounded")     set (1.5, 0.0, 50.0, 0.5, 0.0, 0.0, 1.0, 1.0, 0.75, 0.6);
        else                             set (1.5, 0.0, 50.0, 0.5, 0.0, 0.0, 1.0, 1.0, 0.0, 0.3); // Clear
        return s;
    }

    /** Runs `buffer` through a fresh chain and removes the latency, so the result lines up with the input.
        The last edgeSamples are dropped too: there the oversampling and true-peak filters see the signal
        stop dead, which no steady-state measurement should include. */
    constexpr int edgeSamples = 4096;

    Buffer processAligned (const LimiterChain::Settings& s, Buffer buffer, double sampleRate)
    {
        LimiterChain chain;
        chain.prepare (sampleRate, static_cast<int> (buffer.size()), 512, 0.005, 0.1);
        chain.setSettings (s);
        const int latency = chain.getLatencySamples();
        keel::test::appendSilence (buffer, latency);
        std::mt19937 random (11);
        keel::test::runInBlocks (chain, buffer, random, 512);
        for (auto& channel : buffer)
        {
            channel.erase (channel.begin(), channel.begin() + latency);
            channel.resize (channel.size() - edgeSamples);
        }
        return buffer;
    }

    void scale (Buffer& buffer, double gain)
    {
        for (auto& channel : buffer)
            for (auto& v : channel)
                v = static_cast<float> (v * gain);
    }

    /** Loudness gained (LU) when `dry` is driven `overDb` into `style`, against `dry` simply scaled to the ceiling. */
    double loudnessGained (const std::string& style, const Buffer& dry, double overDb, double sampleRate)
    {
        const auto s = styleSettings (style);
        auto reference = dry;
        scale (reference, s.ceiling);
        auto input = dry;
        scale (input, s.ceiling * std::pow (10.0, overDb / 20.0));
        return keel::test::integratedLufs (processAligned (s, input, sampleRate), sampleRate) - keel::test::integratedLufs (reference, sampleRate);
    }

    /** The drive (dB over the ceiling, 0 to 16) at which `style` gains `target` LU on `dry`, by bisection
        (loudness gained rises with drive), to within 0.005 dB. For comparing styles at equal loudness. */
    double driveForLoudness (const std::string& style, const Buffer& dry, double target, double sampleRate)
    {
        double low = 0.0, high = 16.0;
        while (high - low > 0.005)
        {
            const double middle = 0.5 * (low + high);
            (loudnessGained (style, dry, middle, sampleRate) < target ? low : high) = middle;
        }
        return 0.5 * (low + high);
    }

    //==========================================================================
    void distortionSection()
    {
        out << "## Distortion against gain reduction\n\n"
            << "THD+N of a steady sine driven into the limiter by the amount shown, as Keel ships (Clear style, 4× oversampling, "
            << "true peak 8×, ceiling −1 dB, 48 kHz). Everything that isn't the tone, relative to it (lower is better).\n\n"
            << "| Frequency | 3 dB over | 6 dB over | 12 dB over |\n|---|---|---|---|\n";
        const double sampleRate = 48000.0;
        const auto s = styleSettings ("Clear");
        for (double f : { 40.0, 80.0, 160.0, 1000.0 })
        {
            out << "| " << fixed (f, 0) << " Hz |";
            for (double over : { 3.0, 6.0, 12.0 })
            {
                auto buffer = keel::test::makeSine (2, static_cast<int> (sampleRate * 3), sampleRate, f, s.ceiling * std::pow (10.0, over / 20.0));
                buffer = processAligned (s, buffer, sampleRate);
                out << " " << fixed (keel::test::thdPlusNoiseDb (buffer[0], static_cast<std::size_t> (sampleRate * 2), sampleRate, f), 1) << " dB |";
            }
            out << "\n";
        }
        out << "\n";
    }

    //==========================================================================
    void intermodulationSection()
    {
        out << "## Intermodulation\n\n"
            << "Two-tone tests as Keel ships (Clear style, 4× oversampling, true peak 8×, ceiling −1 dB, 48 kHz), the pair driven "
            << "into the limiter by the amount shown (peak over the ceiling). SMPTE-style: 60 Hz and 7 kHz at 4:1, sidebands "
            << "7 kHz ± 60·k (k = 1..4) relative to 7 kHz. Twin tone: 19 and 20 kHz, equal level; *products* is the second- and "
            << "third-order difference tones, *all other* is everything except the two tones, aliasing included. Lower is better.\n\n"
            << "| Drive | SMPTE IMD | Twin-tone products | Twin-tone all other |\n|---|---|---|---|\n";
        const double sampleRate = 48000.0;
        const auto s = styleSettings ("Clear");
        const int samples = keel::test::imdFftSize * 3 + edgeSamples;
        for (double over : { 0.0, 3.0, 6.0, 12.0 })
        {
            const double peak = s.ceiling * std::pow (10.0, over / 20.0) * (over == 0.0 ? 0.5 : 1.0);
            auto smpte = keel::test::makeTwoTone (2, samples, sampleRate, 60.0, 0.8 * peak, 7000.0, 0.2 * peak);
            smpte = processAligned (s, smpte, sampleRate);
            auto twin = keel::test::makeTwoTone (2, samples, sampleRate, 19000.0, 0.5 * peak, 20000.0, 0.5 * peak);
            twin = processAligned (s, twin, sampleRate);
            const auto r = keel::test::twinToneImd (twin[0], sampleRate, 19000.0, 20000.0);
            out << "| " << (over == 0.0 ? std::string ("6 dB under (no limiting)") : fixed (over, 0) + " dB over") << " | "
                << fixed (keel::test::smpteImdDb (smpte[0], sampleRate, 60.0, 7000.0), 1) << " dB | "
                << fixed (r.difference, 1) << " dB | " << fixed (r.everything, 1) << " dB |\n";
        }
        out << "\n";

        // Steady tones are where a clipper costs, so the clipper styles are shown too.
        out << "The same tests through the styles whose clipper is on (Forward: half the peaks; Rounded: three quarters, "
            << "soft knee):\n\n"
            << "| Style, drive | SMPTE IMD | Twin-tone products | Twin-tone all other |\n|---|---|---|---|\n";
        for (const char* style : { "Forward", "Rounded" })
            for (double over : { 3.0, 6.0, 12.0 })
            {
                const auto c = styleSettings (style);
                const double peak = c.ceiling * std::pow (10.0, over / 20.0);
                auto smpte = keel::test::makeTwoTone (2, samples, sampleRate, 60.0, 0.8 * peak, 7000.0, 0.2 * peak);
                smpte = processAligned (c, smpte, sampleRate);
                auto twin = keel::test::makeTwoTone (2, samples, sampleRate, 19000.0, 0.5 * peak, 20000.0, 0.5 * peak);
                twin = processAligned (c, twin, sampleRate);
                const auto r = keel::test::twinToneImd (twin[0], sampleRate, 19000.0, 20000.0);
                out << "| " << style << ", " << fixed (over, 0) << " dB over | " << fixed (keel::test::smpteImdDb (smpte[0], sampleRate, 60.0, 7000.0), 1)
                    << " dB | " << fixed (r.difference, 1) << " dB | " << fixed (r.everything, 1) << " dB |\n";
            }
        out << "\n";
    }

    //==========================================================================
    void transientSection()
    {
        out << "## Transient preservation\n\n"
            << "A drum-like loop (kick, snare, hats, sustained bass; 120 bpm, 48 kHz, 8 s) driven 8 dB into each style "
            << "(4× oversampling, true peak 8×, ceiling −1 dB). *Loudness gained* is integrated loudness out minus the input's "
            << "when the input is simply scaled to the same ceiling. *Crest factor* is peak over RMS (the input's is "
            << "shown on the first line). *Envelope error* is how far the 1 ms level contour departs from the input's once the "
            << "overall gain change is removed (a pure gain scores 0 dB; lower keeps transients more intact). "
            << "Method: `tests/QualityMeasures.h`.\n\n"
            << "| Style | Loudness gained | Crest factor | Envelope error |\n|---|---|---|---|\n";
        const double sampleRate = 48000.0;
        const auto dry = keel::test::makeDrumLoop (2, static_cast<int> (sampleRate * 8), sampleRate);
        const auto skip = static_cast<std::size_t> (sampleRate);
        double clearGained = 0.0, clearEnvelope = 0.0;

        {
            auto reference = dry;
            scale (reference, styleSettings ("Clear").ceiling);
            out << "| Input, scaled to the ceiling | 0.0 LU | " << fixed (keel::test::crestFactorDb (reference, skip), 1) << " dB | 0.00 dB |\n";
        }
        for (const char* style : { "Clear", "Dense", "Punch", "Steady Bass", "Forward", "Wide", "Rounded" })
        {
            const auto s = styleSettings (style);
            auto reference = dry;
            scale (reference, s.ceiling);
            auto input = dry;
            scale (input, s.ceiling * std::pow (10.0, 8.0 / 20.0));
            const auto output = processAligned (s, input, sampleRate);

            const double gained = keel::test::integratedLufs (output, sampleRate) - keel::test::integratedLufs (reference, sampleRate);
            const double envelope = keel::test::envelopeErrorDb (input, output, sampleRate, skip);
            out << "| " << style << " | " << fixed (gained, 1) << " LU | " << fixed (keel::test::crestFactorDb (output, skip), 1)
                << " dB | " << fixed (envelope, 2) << " dB |\n";
            check (keel::test::samplePeak (output) <= static_cast<float> (s.ceiling), std::string ("ceiling in transient test, ") + style);
            if (std::string (style) == "Clear")
            {
                clearGained = gained;
                clearEnvelope = envelope;
            }
        }

        // Rounded's clipper makes it louder at the same drive, so it is also compared at equal loudness.
        {
            const auto s = styleSettings ("Rounded");
            const double over = driveForLoudness ("Rounded", dry, clearGained, sampleRate);
            auto reference = dry;
            scale (reference, s.ceiling);
            auto input = dry;
            scale (input, s.ceiling * std::pow (10.0, over / 20.0));
            const auto output = processAligned (s, input, sampleRate);
            const double gained = keel::test::integratedLufs (output, sampleRate) - keel::test::integratedLufs (reference, sampleRate);
            const double envelope = keel::test::envelopeErrorDb (input, output, sampleRate, skip);
            out << "| Rounded at Clear's loudness gained (" << fixed (over, 1) << " dB over) | " << fixed (gained, 1) << " LU | "
                << fixed (keel::test::crestFactorDb (output, skip), 1) << " dB | " << fixed (envelope, 2) << " dB |\n";
            check (envelope < clearEnvelope, "Rounded keeps transients better than Clear at equal loudness");
        }
        out << "\n";
    }

    //==========================================================================
    /** The plug-in's Distortion readout (DistortionMeter) over `output` against `input`, lined up, from `from` on. */
    double distortionReadingDb (const Buffer& input, const Buffer& output, std::size_t from, double sampleRate)
    {
        keel::DistortionMeter meter;
        meter.prepare (sampleRate, static_cast<int> (output.size()));
        const std::size_t length = output[0].size();
        std::vector<const float*> x (output.size()), y (output.size());
        for (std::size_t start = from; start < length; start += 512)
        {
            const auto n = static_cast<int> (std::min<std::size_t> (512, length - start));
            for (std::size_t ch = 0; ch < output.size(); ++ch)
            {
                x[ch] = input[ch].data() + start;
                y[ch] = output[ch].data() + start;
            }
            meter.process (x.data(), y.data(), static_cast<int> (output.size()), n);
        }
        return meter.getOverallDb();
    }

    std::string readingText (double value)
    {
        return std::isfinite (value) ? fixed (value, 1) + " dB" : (value < 0.0 ? "−∞" : "no reading");
    }

    void distortionReadoutSection()
    {
        out << "## Distortion readout\n\n"
            << "The plug-in shows what limiting costs beside what it gains: *Gained* (short-term loudness out minus in) and "
            << "*Distortion* (`source/engine/DistortionMeter.h`): each 100 ms, per channel, the input lined up with the output "
            << "is fitted to the output with the one gain that matches best; what's left (gain moving within the 100 ms, "
            << "clipping, the true-peak stage, dither) is read against the fitted part, over the last 400 ms and since reset. "
            << "It only reads the audio, never changes it. Below, *overall* readings from the engine (4× oversampling, "
            << "true peak 8×, ceiling −1 dB, 48 kHz).\n\n"
            << "### Against THD+N on a steady tone\n\n"
            << "1 kHz sine driven into the style by the amount shown; readout and THD+N (*Distortion against gain reduction*'s "
            << "method) over the same last 2 s. For a steady tone the two measure the same thing, so they should agree; at the "
            << "float floor (below about −120 dB) both read noise.\n\n"
            << "| Style | Drive | Readout | THD+N |\n|---|---|---|---|\n";
        const double sampleRate = 48000.0;
        const auto from = static_cast<std::size_t> (sampleRate);
        for (const char* style : { "Clear", "Forward", "Rounded" })
        {
            const auto s = styleSettings (style);
            for (double over : { 3.0, 6.0, 12.0 })
            {
                const auto input = keel::test::makeSine (2, static_cast<int> (sampleRate * 3) + edgeSamples, sampleRate, 1000.0, s.ceiling * std::pow (10.0, over / 20.0));
                const auto output = processAligned (s, input, sampleRate);
                const double reading = distortionReadingDb (input, output, from, sampleRate);
                const double thd = keel::test::thdPlusNoiseDb (output[0], from, sampleRate, 1000.0);
                out << "| " << style << " | " << fixed (over, 0) << " dB over | " << readingText (reading) << " | " << fixed (thd, 1) << " dB |\n";
                if (thd > -120.0)
                    check (std::abs (reading - thd) < 0.5, std::string ("distortion readout agrees with THD+N, ") + style);
            }
        }

        out << "\n### On the drum loop\n\n"
            << "The *Transient preservation* loop driven 8 dB into each style, readout over all but the first second. The "
            << "first two lines are the loop 6 dB under the ceiling, where nothing is limited: without oversampling the "
            << "output is the input, bit for bit; with it, the readout finds the oversampling filters' own small in-band "
            << "departure from a pure delay on this broadband loop (its hats run up to Nyquist). Steady tones null below "
            << "−138 dBFS (*Latency and null*), since a filter's ripple at one frequency is just a gain.\n\n"
            << "| Style | Loudness gained | Distortion readout |\n|---|---|---|\n";
        const auto dry = keel::test::makeDrumLoop (2, static_cast<int> (sampleRate * 8), sampleRate);
        for (int factor : { 1, 4 })
        {
            auto s = styleSettings ("Clear");
            s.oversampling = factor;
            auto input = dry;
            scale (input, s.ceiling * std::pow (10.0, -6.0 / 20.0));
            const auto output = processAligned (s, input, sampleRate);
            const double reading = distortionReadingDb (input, output, from, sampleRate);
            out << "| Clear, 6 dB under (no limiting), " << (factor == 1 ? std::string ("no oversampling") : std::to_string (factor) + "×") << " | "
                << fixed (keel::test::integratedLufs (output, sampleRate) - keel::test::integratedLufs (input, sampleRate), 1)
                << " LU | " << readingText (reading) << " |\n";
            check (reading < (factor == 1 ? -120.0 : -80.0), "distortion readout at zero gain reduction");
        }
        for (const char* style : { "Clear", "Dense", "Punch", "Steady Bass", "Forward", "Wide", "Rounded" })
        {
            const auto s = styleSettings (style);
            auto reference = dry;
            scale (reference, s.ceiling);
            auto input = dry;
            scale (input, s.ceiling * std::pow (10.0, 8.0 / 20.0));
            const auto output = processAligned (s, input, sampleRate);
            const double gained = keel::test::integratedLufs (output, sampleRate) - keel::test::integratedLufs (reference, sampleRate);
            out << "| " << style << " | " << fixed (gained, 1) << " LU | " << readingText (distortionReadingDb (input, output, from, sampleRate)) << " |\n";
        }
        out << "\n";
    }

    //==========================================================================
    void finePeaksSection()
    {
        out << "## Fine peaks\n\n"
            << "The fast stage reading the crest between its samples (off by default; see `source/engine/PeakLimiter.h`), "
            << "Clear style otherwise, 48 kHz. Without it, the gain on a steady high twin tone follows the sampled crest as it "
            << "drifts against the sample grid (sidebands about ±3 Hz around each tone); with it, only the crest itself counts. "
            << "What's left is the twin tone's own true peak changing from beat to beat (sidebands at about ±19 Hz, where its "
            << "crests and beats realign), which any peak limiter whose release is quicker than that follows. Same methods as above.\n\n"
            << "| Measure | Off (default) | On |\n|---|---|---|\n";
        const double sampleRate = 48000.0;
        const int samples = keel::test::imdFftSize * 3 + edgeSamples;
        auto settings = [] (bool fine) { auto s = styleSettings ("Clear"); s.finePeaks = fine; return s; };
        auto both = [&] (const std::string& name, auto measure, int places, const std::string& unit)
        {
            const double off = measure (settings (false)), on = measure (settings (true));
            out << "| " << name << " | " << fixed (off, places) << unit << " | " << fixed (on, places) << unit << " |\n";
            return std::pair { off, on };
        };

        for (double over : { 3.0, 6.0, 12.0 })
        {
            auto twin = [&] (const LimiterChain::Settings& s)
            {
                const double peak = s.ceiling * std::pow (10.0, over / 20.0);
                auto buffer = keel::test::makeTwoTone (2, samples, sampleRate, 19000.0, 0.5 * peak, 20000.0, 0.5 * peak);
                return keel::test::twinToneImd (processAligned (s, buffer, sampleRate)[0], sampleRate, 19000.0, 20000.0);
            };
            const auto [off, on] = both ("Twin tone, all other, " + fixed (over, 0) + " dB over",
                                         [&] (const LimiterChain::Settings& s) { return twin (s).everything; }, 1, " dB");
            check (on < off - 15.0, "fine peaks steady the twin-tone gain at " + fixed (over, 0) + " dB over");
            both ("Twin tone, difference products, " + fixed (over, 0) + " dB over",
                  [&] (const LimiterChain::Settings& s) { return twin (s).difference; }, 1, " dB");
        }

        {
            // A hold longer than the realignment period (about 52 ms) rides over the twin tone's own
            // true-peak changes too; without fine peaks it can't, since the sampled crest drifts far slower.
            auto held = [&] (bool fine)
            {
                auto s = settings (fine);
                s.holdSeconds = 0.06;
                const double peak = s.ceiling * std::pow (10.0, 6.0 / 20.0);
                auto buffer = keel::test::makeTwoTone (2, samples, sampleRate, 19000.0, 0.5 * peak, 20000.0, 0.5 * peak);
                return keel::test::twinToneImd (processAligned (s, buffer, sampleRate)[0], sampleRate, 19000.0, 20000.0).everything;
            };
            out << "| Twin tone, all other, 6 dB over, hold 60 ms | " << fixed (held (false), 1) << " dB | " << fixed (held (true), 1) << " dB |\n";
        }

        both ("SMPTE IMD, 6 dB over", [&] (const LimiterChain::Settings& s)
              {
                  const double peak = s.ceiling * std::pow (10.0, 6.0 / 20.0);
                  auto buffer = keel::test::makeTwoTone (2, samples, sampleRate, 60.0, 0.8 * peak, 7000.0, 0.2 * peak);
                  return keel::test::smpteImdDb (processAligned (s, buffer, sampleRate)[0], sampleRate, 60.0, 7000.0);
              }, 1, " dB");

        for (double f : { 40.0, 1000.0 })
            both ("THD+N, " + fixed (f, 0) + " Hz, 6 dB over", [&] (const LimiterChain::Settings& s)
                  {
                      auto buffer = keel::test::makeSine (2, static_cast<int> (sampleRate * 3), sampleRate, f, s.ceiling * std::pow (10.0, 6.0 / 20.0));
                      buffer = processAligned (s, buffer, sampleRate);
                      return keel::test::thdPlusNoiseDb (buffer[0], static_cast<std::size_t> (sampleRate * 2), sampleRate, f);
                  }, 1, " dB");

        {
            const auto dry = keel::test::makeDrumLoop (2, static_cast<int> (sampleRate * 8), sampleRate);
            const auto skip = static_cast<std::size_t> (sampleRate);
            auto drums = [&] (const LimiterChain::Settings& s)
            {
                auto reference = dry;
                scale (reference, s.ceiling);
                auto input = dry;
                scale (input, s.ceiling * std::pow (10.0, 8.0 / 20.0));
                const auto output = processAligned (s, input, sampleRate);
                check (keel::test::samplePeak (output) <= static_cast<float> (s.ceiling), "ceiling in fine-peaks drum test");
                struct { double gained, crest, envelope; } r { keel::test::integratedLufs (output, sampleRate) - keel::test::integratedLufs (reference, sampleRate),
                                                               keel::test::crestFactorDb (output, skip),
                                                               keel::test::envelopeErrorDb (input, output, sampleRate, skip) };
                return r;
            };
            both ("Drum loop 8 dB over: loudness gained", [&] (const LimiterChain::Settings& s) { return drums (s).gained; }, 2, " LU");
            both ("Drum loop 8 dB over: crest factor", [&] (const LimiterChain::Settings& s) { return drums (s).crest; }, 2, " dB");
            both ("Drum loop 8 dB over: envelope error", [&] (const LimiterChain::Settings& s) { return drums (s).envelope; }, 2, " dB");
        }
        out << "\n";
    }

    //==========================================================================
    void tightSection()
    {
        out << "## Tight true peak\n\n"
            << "The true-peak stage bounding each grid interval's peak with a cubic instead of aiming the whole grid margin low "
            << "(off by default; the bound and its proof are in `source/engine/TruePeakStage.h`). The main stage aims where "
            << "the bound allows, so less headroom goes unused (Ceiling table above: true peak within 0.01 dB of the ceiling "
            << "on an 8× grid instead of 0.11–0.18 dB). Clear style otherwise (4× oversampling, true peak 8×), 48 kHz; same "
            << "methods as above. The drum loop's true peak is measured on a 32× grid, relative to the ceiling.\n\n"
            << "| Measure | Off (default) | On |\n|---|---|---|\n";
        const double sampleRate = 48000.0;
        const int samples = keel::test::imdFftSize * 3 + edgeSamples;
        auto settings = [] (bool tight) { auto s = styleSettings ("Clear"); s.tightTruePeak = tight; return s; };
        auto both = [&] (const std::string& name, auto measure, int places, const std::string& unit)
        {
            const double off = measure (settings (false)), on = measure (settings (true));
            out << "| " << name << " | " << fixed (off, places) << unit << " | " << fixed (on, places) << unit << " |\n";
            return std::pair { off, on };
        };

        for (double f : { 40.0, 80.0, 160.0, 1000.0 })
            both ("THD+N, " + fixed (f, 0) + " Hz, 6 dB over", [&] (const LimiterChain::Settings& s)
                  {
                      auto buffer = keel::test::makeSine (2, static_cast<int> (sampleRate * 3), sampleRate, f, s.ceiling * std::pow (10.0, 6.0 / 20.0));
                      buffer = processAligned (s, buffer, sampleRate);
                      return keel::test::thdPlusNoiseDb (buffer[0], static_cast<std::size_t> (sampleRate * 2), sampleRate, f);
                  }, 1, " dB");

        both ("SMPTE IMD, 6 dB over", [&] (const LimiterChain::Settings& s)
              {
                  const double peak = s.ceiling * std::pow (10.0, 6.0 / 20.0);
                  auto buffer = keel::test::makeTwoTone (2, samples, sampleRate, 60.0, 0.8 * peak, 7000.0, 0.2 * peak);
                  return keel::test::smpteImdDb (processAligned (s, buffer, sampleRate)[0], sampleRate, 60.0, 7000.0);
              }, 1, " dB");

        auto twin = [&] (const LimiterChain::Settings& s)
        {
            const double peak = s.ceiling * std::pow (10.0, 6.0 / 20.0);
            auto buffer = keel::test::makeTwoTone (2, samples, sampleRate, 19000.0, 0.5 * peak, 20000.0, 0.5 * peak);
            return keel::test::twinToneImd (processAligned (s, buffer, sampleRate)[0], sampleRate, 19000.0, 20000.0);
        };
        both ("Twin tone, difference products, 6 dB over", [&] (const LimiterChain::Settings& s) { return twin (s).difference; }, 1, " dB");
        both ("Twin tone, all other, 6 dB over", [&] (const LimiterChain::Settings& s) { return twin (s).everything; }, 1, " dB");

        {
            const auto dry = keel::test::makeDrumLoop (2, static_cast<int> (sampleRate * 8), sampleRate);
            const auto skip = static_cast<std::size_t> (sampleRate);
            auto drums = [&] (const LimiterChain::Settings& s)
            {
                auto reference = dry;
                scale (reference, s.ceiling);
                auto input = dry;
                scale (input, s.ceiling * std::pow (10.0, 8.0 / 20.0));
                const auto output = processAligned (s, input, sampleRate);
                check (truePeakOf (output, 32) <= static_cast<float> (s.ceiling) * 1.0000115f, "true-peak ceiling in tight drum test");
                struct { double gained, crest, envelope, truePeak; } r { keel::test::integratedLufs (output, sampleRate) - keel::test::integratedLufs (reference, sampleRate),
                                                                         keel::test::crestFactorDb (output, skip),
                                                                         keel::test::envelopeErrorDb (input, output, sampleRate, skip),
                                                                         20.0 * std::log10 (truePeakOf (output, 32) / s.ceiling) };
                return r;
            };
            both ("Drum loop 8 dB over: true peak", [&] (const LimiterChain::Settings& s) { return drums (s).truePeak; }, 3, " dB");
            both ("Drum loop 8 dB over: loudness gained", [&] (const LimiterChain::Settings& s) { return drums (s).gained; }, 2, " LU");
            both ("Drum loop 8 dB over: crest factor", [&] (const LimiterChain::Settings& s) { return drums (s).crest; }, 2, " dB");
            both ("Drum loop 8 dB over: envelope error", [&] (const LimiterChain::Settings& s) { return drums (s).envelope; }, 2, " dB");
        }
        out << "\n";
    }

    //==========================================================================
    void dcFilterSection()
    {
        out << "## DC filter\n\n"
            << "Removing DC offset before the limiter (off by default; a second-order Butterworth high-pass at "
            << fixed (keel::DcFilter::cornerHz, 0) << " Hz, see `source/engine/DcFilter.h`). Clear style otherwise (4× oversampling, "
            << "true peak 8×, ceiling −1 dB), 48 kHz. *Response* is a sine 6 dB under the ceiling through the whole chain, "
            << "fitted over one second after settling, relative to the input (phase at the reported latency). *Offset left* "
            << "is the mean of the output over one second (1000 whole cycles of a 1 kHz tone riding a −20 dBFS offset). "
            << "*Settling* is how long a −6 dBFS offset takes to stay 60 dB down. The drum loop is driven 8 dB over; "
            << "*positive / negative peak* are its largest excursions each way relative to the ceiling; "
            << "*envelope error against what the limiter receives* compares with the filtered input when the filter is on, "
            << "since the plain figure also counts the filter's own change (the offset gone, the loop's lowest bass turned in phase).\n\n"
            << "| Measure | Off (default) | On |\n|---|---|---|\n";
        const double sampleRate = 48000.0;
        auto settings = [] (bool dc) { auto s = styleSettings ("Clear"); s.dcFilter = dc; return s; };
        auto both = [&] (const std::string& name, auto measure, int places, const std::string& unit)
        {
            const double off = measure (settings (false)), on = measure (settings (true));
            out << "| " << name << " | " << fixed (off, places) << unit << " | " << fixed (on, places) << unit << " |\n";
            return std::pair { off, on };
        };
        auto render = [&] (const LimiterChain::Settings& s, keel::test::Buffer buffer, int& latency)
        {
            LimiterChain chain;
            chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
            chain.setSettings (s);
            std::mt19937 random (31);
            keel::test::runInBlocks (chain, buffer, random, 512);
            latency = chain.getLatencySamples();
            return buffer;
        };
        // Amplitude and phase of a whole-hertz sine over the last second, `delay` samples behind.
        auto fit = [&] (const std::vector<float>& x, double hz, int delay)
        {
            double sn = 0.0, cs = 0.0;
            const auto count = static_cast<std::size_t> (sampleRate);
            for (std::size_t n = x.size() - count; n < x.size(); ++n)
            {
                const double w = 2.0 * std::numbers::pi * hz * (static_cast<double> (n) - delay) / sampleRate;
                sn += x[n] * std::sin (w);
                cs += x[n] * std::cos (w);
            }
            return std::pair { std::hypot (sn, cs) * 2.0 / static_cast<double> (count), std::atan2 (cs, sn) * 180.0 / std::numbers::pi };
        };

        int latencyOff = 0, latencyOn = 0;
        for (double hz : { 5.0, 10.0, 20.0, 40.0, 1000.0 })
        {
            auto response = [&] (const LimiterChain::Settings& s, bool phase)
            {
                auto input = keel::test::makeSine (2, static_cast<int> (sampleRate * 5), sampleRate, hz, 0.5 * s.ceiling);
                int latency = 0;
                const auto output = render (s, input, latency);
                (s.dcFilter ? latencyOn : latencyOff) = latency;
                const auto [inAmp, inPhase] = fit (input[0], hz, 0);
                const auto [outAmp, outPhase] = fit (output[0], hz, latency);
                double turn = outPhase - inPhase;
                turn -= 360.0 * std::round (turn / 360.0);
                return phase ? turn : 20.0 * std::log10 (outAmp / inAmp);
            };
            const auto [off, on] = both ("Response at " + fixed (hz, 0) + " Hz", [&] (const LimiterChain::Settings& s) { return response (s, false); }, 3, " dB");
            if (hz >= 20.0)
                check (on > -0.02 && std::abs (off) < 0.001, "DC filter response at " + fixed (hz, 0) + " Hz");
            if (hz == 20.0 || hz == 40.0)
                both ("Phase at " + fixed (hz, 0) + " Hz", [&] (const LimiterChain::Settings& s) { return response (s, true); }, 1, "°");
        }
        out << "| Latency | " << latencyOff << " samples | " << latencyOn << " samples |\n";
        check (latencyOff == latencyOn, "DC filter adds no latency");

        {
            auto offsetLeft = [&] (const LimiterChain::Settings& s)
            {
                auto input = keel::test::makeSine (2, static_cast<int> (sampleRate * 4), sampleRate, 1000.0, 0.4 * s.ceiling);
                for (auto& ch : input)
                    for (auto& v : ch)
                        v += 0.1f;
                int latency = 0;
                const auto output = render (s, input, latency);
                double mean = 0.0;
                const auto count = static_cast<std::size_t> (sampleRate);
                for (std::size_t n = output[0].size() - count; n < output[0].size(); ++n)
                    mean += output[0][n];
                return 20.0 * std::log10 (std::abs (mean / static_cast<double> (count)) + 1.0e-12);
            };
            const auto [off, on] = both ("Offset left from −20 dBFS", offsetLeft, 1, " dBFS");
            check (on < -120.0, "DC filter removes the offset");
        }

        {
            keel::DcFilter filter;
            filter.prepare (sampleRate, 1);
            filter.setEnabled (true);
            std::vector<float> step (static_cast<std::size_t> (sampleRate), 0.5f);
            float* p[] = { step.data() };
            filter.process (p, 1, static_cast<int> (step.size()));
            std::size_t last = 0;
            for (std::size_t n = 0; n < step.size(); ++n)
                if (std::abs (step[n]) > 0.5e-3f)
                    last = n;
            out << "| Settling to −60 dB | n/a | " << fixed (1000.0 * static_cast<double> (last) / sampleRate, 0) << " ms |\n";
        }

        for (bool offset : { true, false })
        {
            const auto dry = keel::test::makeDrumLoop (2, static_cast<int> (sampleRate * 8), sampleRate);
            const auto skip = static_cast<std::size_t> (sampleRate);
            auto drums = [&] (const LimiterChain::Settings& s)
            {
                auto reference = dry;
                scale (reference, s.ceiling);
                auto input = dry;
                scale (input, s.ceiling * std::pow (10.0, 8.0 / 20.0));
                if (offset)
                    for (auto& ch : input)
                        for (auto& v : ch)
                            v += 0.1f;
                const auto output = processAligned (s, input, sampleRate);
                check (keel::test::samplePeak (output) <= static_cast<float> (s.ceiling), "ceiling in DC filter drum test");
                float up = 0.0f, down = 0.0f;
                for (const auto& ch : output)
                    for (std::size_t n = skip; n < ch.size(); ++n)
                    {
                        up = std::max (up, ch[n]);
                        down = std::min (down, ch[n]);
                    }
                // What the limiter itself receives: with the filter on, the filtered input.
                auto received = input;
                if (s.dcFilter)
                {
                    keel::DcFilter filter;
                    filter.prepare (sampleRate, 2);
                    filter.setEnabled (true);
                    std::mt19937 random (3);
                    keel::test::runInBlocks (filter, received, random, 512);
                }
                struct { double gained, envelope, envelopeReceived, up, down; } r { keel::test::integratedLufs (output, sampleRate) - keel::test::integratedLufs (reference, sampleRate),
                                                                  keel::test::envelopeErrorDb (input, output, sampleRate, skip),
                                                                  keel::test::envelopeErrorDb (received, output, sampleRate, skip),
                                                                  20.0 * std::log10 (up / s.ceiling), 20.0 * std::log10 (-down / s.ceiling) };
                return r;
            };
            const std::string name = offset ? "Drum loop on a −20 dBFS offset" : "Drum loop, no offset";
            const auto [off, on] = both (name + ": loudness gained", [&] (const LimiterChain::Settings& s) { return drums (s).gained; }, 2, " LU");
            if (offset)
            {
                check (on > off + 0.2, "DC filter gives back the offset's headroom");
                both (name + ": positive peak", [&] (const LimiterChain::Settings& s) { return drums (s).up; }, 2, " dB");
                both (name + ": negative peak", [&] (const LimiterChain::Settings& s) { return drums (s).down; }, 2, " dB");
            }
            both (name + ": envelope error", [&] (const LimiterChain::Settings& s) { return drums (s).envelope; }, 2, " dB");
            // The figure above counts the filter's own change (the offset gone, low bass turned in phase)
            // as error; against the filtered input it shows what the limiter does to the transients.
            const auto [eOff, eOn] = both (name + ": envelope error against what the limiter receives",
                                           [&] (const LimiterChain::Settings& s) { return drums (s).envelopeReceived; }, 2, " dB");
            check (eOn <= eOff + 0.05, "DC filter doesn't cost the limiter transient detail");
        }

        for (double hz : { 40.0, 1000.0 })
            both ("THD+N, " + fixed (hz, 0) + " Hz, 6 dB over", [&] (const LimiterChain::Settings& s)
                  {
                      auto buffer = keel::test::makeSine (2, static_cast<int> (sampleRate * 3), sampleRate, hz, s.ceiling * std::pow (10.0, 6.0 / 20.0));
                      buffer = processAligned (s, buffer, sampleRate);
                      return keel::test::thdPlusNoiseDb (buffer[0], static_cast<std::size_t> (sampleRate * 2), sampleRate, hz);
                  }, 1, " dB");
        out << "\n";
    }

    //==========================================================================
    void lookaheadSection()
    {
        out << "## Lookahead\n\n"
            << "The fast stage's look-ahead (new Lookahead control; 5 ms, the most, is the default and how Keel always played). "
            << "It sets most of the latency, and how long before a peak the gain starts to move: the stage takes the lowest gain "
            << "needed over the look-ahead window, then smooths it over the attack. Clear style otherwise (attack 1.5 ms, so at "
            << "0.5 and 0.1 ms the attack is capped to the look-ahead), 4× oversampling, true peak 8×, ceiling −1 dB, 48 kHz; "
            << "latency at 44.1 kHz. Drum loop 8 dB over and tones 6 dB over, same methods as above.\n\n"
            << "| Lookahead | Latency | Drum loop: loudness gained | crest factor | envelope error | THD+N 1 kHz | THD+N 40 Hz "
            << "| SMPTE IMD | Twin tone all other |\n|---|---|---|---|---|---|---|---|---|\n";
        const double sampleRate = 48000.0;
        const int samples = keel::test::imdFftSize * 3 + edgeSamples;
        const auto dry = keel::test::makeDrumLoop (2, static_cast<int> (sampleRate * 8), sampleRate);
        const auto skip = static_cast<std::size_t> (sampleRate);

        for (double ms : { 5.0, 3.0, 1.5, 0.5, 0.1 })
        {
            auto s = styleSettings ("Clear");
            s.lookaheadSeconds = ms == 5.0 ? 0.0 : ms / 1000.0;

            LimiterChain at44;
            at44.prepare (44100.0, 2, 512, 0.005, 0.1);
            at44.setSettings (s);
            const int latency = at44.getLatencySamples();

            auto reference = dry;
            scale (reference, s.ceiling);
            auto input = dry;
            scale (input, s.ceiling * std::pow (10.0, 8.0 / 20.0));
            const auto output = processAligned (s, input, sampleRate);
            check (keel::test::samplePeak (output) <= static_cast<float> (s.ceiling), "ceiling in lookahead drum test");
            const double gained = keel::test::integratedLufs (output, sampleRate) - keel::test::integratedLufs (reference, sampleRate);
            const double envelope = keel::test::envelopeErrorDb (input, output, sampleRate, skip);

            const double over6 = s.ceiling * std::pow (10.0, 6.0 / 20.0);
            auto thd = [&] (double f)
            {
                auto buffer = keel::test::makeSine (2, static_cast<int> (sampleRate * 3), sampleRate, f, over6);
                buffer = processAligned (s, buffer, sampleRate);
                return keel::test::thdPlusNoiseDb (buffer[0], static_cast<std::size_t> (sampleRate * 2), sampleRate, f);
            };
            auto smpte = keel::test::makeTwoTone (2, samples, sampleRate, 60.0, 0.8 * over6, 7000.0, 0.2 * over6);
            smpte = processAligned (s, smpte, sampleRate);
            auto twin = keel::test::makeTwoTone (2, samples, sampleRate, 19000.0, 0.5 * over6, 20000.0, 0.5 * over6);
            twin = processAligned (s, twin, sampleRate);

            out << "| " << fixed (ms, 1) << " ms" << (ms == 5.0 ? " (default)" : "") << " | " << latency << " samples ("
                << fixed (1000.0 * latency / 44100.0, 2) << " ms) | " << fixed (gained, 2) << " LU | "
                << fixed (keel::test::crestFactorDb (output, skip), 2) << " dB | " << fixed (envelope, 2) << " dB | "
                << fixed (thd (1000.0), 1) << " dB | " << fixed (thd (40.0), 1) << " dB | "
                << fixed (keel::test::smpteImdDb (smpte[0], sampleRate, 60.0, 7000.0), 1) << " dB | "
                << fixed (keel::test::twinToneImd (twin[0], sampleRate, 19000.0, 20000.0).everything, 1) << " dB |\n";
        }
        out << "\n";
    }

    //==========================================================================
    struct StereoFigures
    {
        double wander = 0.0, rightMovement = 0.0, leftMovement = 0.0, gained = 0.0;
        bool withinCeiling = false;
    };

    /** Each channel's gain in dB, every 5 ms: the least-squares fit of the output to
        the lined-up input over that frame. Frames where a channel is near silence are
        left out (the result then holds the previous frame's value). */
    std::vector<std::vector<double>> frameGainsDb (const Buffer& input, const Buffer& output, double sampleRate)
    {
        const auto frame = static_cast<std::size_t> (std::lround (0.005 * sampleRate));
        const std::size_t frames = output[0].size() / frame;
        std::vector<std::vector<double>> gains (input.size(), std::vector<double> (frames, 0.0));
        for (std::size_t ch = 0; ch < input.size(); ++ch)
        {
            double last = 0.0;
            for (std::size_t f = 0; f < frames; ++f)
            {
                double xy = 0.0, xx = 0.0;
                for (std::size_t n = f * frame; n < (f + 1) * frame; ++n)
                {
                    xy += static_cast<double> (input[ch][n]) * output[ch][n];
                    xx += static_cast<double> (input[ch][n]) * input[ch][n];
                }
                if (xx > 1.0e-6 * static_cast<double> (frame) && xy > 0.0)
                    last = 20.0 * std::log10 (xy / xx);
                gains[ch][f] = last;
            }
        }
        return gains;
    }

    /** Centred moving average over `width` frames (shorter at the ends). */
    std::vector<double> movingAverage (const std::vector<double>& x, std::size_t width)
    {
        std::vector<double> y (x.size());
        const std::size_t half = width / 2;
        for (std::size_t i = 0; i < x.size(); ++i)
        {
            const std::size_t from = i > half ? i - half : 0, to = std::min (x.size(), i + half + 1);
            double sum = 0.0;
            for (std::size_t k = from; k < to; ++k)
                sum += x[k];
            y[i] = sum / static_cast<double> (to - from);
        }
        return y;
    }

    /** The wide mix driven overDb into `s`: how far the image moves and how much each channel's gain moves fast. */
    StereoFigures stereoFigures (const LimiterChain::Settings& s, const Buffer& dry, double overDb, double sampleRate)
    {
        auto reference = dry;
        scale (reference, s.ceiling);
        auto input = dry;
        scale (input, s.ceiling * std::pow (10.0, overDb / 20.0));
        const auto output = processAligned (s, input, sampleRate);

        StereoFigures figures;
        figures.withinCeiling = keel::test::samplePeak (output) <= static_cast<float> (s.ceiling);
        figures.gained = keel::test::integratedLufs (output, sampleRate) - keel::test::integratedLufs (reference, sampleRate);

        const auto gains = frameGainsDb (input, output, sampleRate);
        const std::size_t slowWidth = 61; // 0.3 s of 5 ms frames
        const auto slowLeft = movingAverage (gains[0], slowWidth), slowRight = movingAverage (gains[1], slowWidth);
        const std::size_t from = 400; // skip the first 2 s
        double wander = 0.0, right = 0.0, left = 0.0;
        std::size_t count = 0;
        for (std::size_t f = from; f + slowWidth < gains[0].size(); ++f, ++count)
        {
            wander += std::pow (slowLeft[f] - slowRight[f], 2.0);
            right += std::pow (gains[1][f] - slowRight[f], 2.0);
            left += std::pow (gains[0][f] - slowLeft[f], 2.0);
        }
        figures.wander = std::sqrt (wander / static_cast<double> (count));
        figures.rightMovement = std::sqrt (right / static_cast<double> (count));
        figures.leftMovement = std::sqrt (left / static_cast<double> (count));
        return figures;
    }

    void steadyLinkSection()
    {
        out << "## Steady link\n\n"
            << "Steady Link (new, 0 % by default, which is how Keel always played): below Stereo Link 100 %, each channel's fast "
            << "stage limits its own peaks, and Steady Link shares only the slow part of the gain. Each channel keeps a 0.25 s "
            << "average of its log gain, and every channel is turned down by Steady Link × how far its average sits above the "
            << "lowest one. That can only lower a gain, so the ceiling holds (tested). Signal: the wide mix (`makeWideMix`: "
            << "piano and voice centred, drums hard left, a held synth hard right 4 s on and 4 s off), 8 dB over, 44.1 kHz, "
            << "20 s; style settings otherwise as named. Each channel's gain is fitted every 5 ms; *image wander* is the RMS "
            << "difference between the channels' gains averaged over 0.3 s (the centred parts move off centre by this much); "
            << "*fast movement* is the RMS of each channel's gain about its own 0.3 s average (the right channel has no drums, so "
            << "its fast movement is the left channel's drums pulling it down).\n\n"
            << "| Settings | Image wander | Fast movement, right (no drums) | Fast movement, left (drums) | Loudness gained | Within ceiling |\n"
            << "|---|---|---|---|---|---|\n";
        const double sampleRate = 44100.0;
        const auto dry = keel::test::makeWideMix (static_cast<int> (sampleRate * 20), sampleRate);
        struct Case { std::string name; LimiterChain::Settings settings; };
        std::vector<Case> cases;
        cases.push_back ({ "Clear (stereo link 100 %)", styleSettings ("Clear") });
        cases.push_back ({ "Wide (stereo link 50 %)", styleSettings ("Wide") });
        for (double steady : { 0.5, 1.0 })
        {
            auto s = styleSettings ("Wide");
            s.steadyLink = steady;
            cases.push_back ({ "Wide, steady link " + fixed (100.0 * steady, 0) + " %", s });
        }
        for (double steady : { 0.0, 1.0 })
        {
            auto s = styleSettings ("Wide");
            s.stereoLink = 0.0;
            s.steadyLink = steady;
            cases.push_back ({ "Wide, stereo link 0 %, steady link " + fixed (100.0 * steady, 0) + " %", s });
        }
        for (const auto& c : cases)
        {
            const auto f = stereoFigures (c.settings, dry, 8.0, sampleRate);
            out << "| " << c.name << " | " << fixed (f.wander, 2) << " dB | " << fixed (f.rightMovement, 2) << " dB | "
                << fixed (f.leftMovement, 2) << " dB | " << fixed (f.gained, 2) << " LU | " << (f.withinCeiling ? "yes" : "**no**") << " |\n";
            check (f.withinCeiling, "ceiling in steady link test, " + c.name);
        }
        out << "\n";
    }

    //==========================================================================
    void cpuSection (double seconds)
    {
        out << "## CPU\n\n"
            << "Time to process " << fixed (seconds, 0) << " s of stereo music-like material (a sum of sines driven about 6 dB into "
            << "the limiter) at 44.1 kHz in 512-sample blocks, as a share of one core of the machine that made this report "
            << "(CI: a shared cloud runner, so treat figures as relative; the best of three runs). Clear style otherwise. Lower is better.\n\n"
            << "| Mode | CPU (one core) |\n|---|---|\n";
        const double sampleRate = 44100.0;
        std::mt19937 random (23);
        const auto material = keel::test::makeBandLimited (2, static_cast<int> (seconds * sampleRate), sampleRate, 16000.0, 1.8, random);

        auto row = [&] (const std::string& name, LimiterChain::Settings s)
        {
            LimiterChain chain;
            chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
            chain.setSettings (s);
            double best = 1.0e30;
            for (int run = 0; run < 3; ++run)
            {
                auto buffer = material;
                const auto start = std::chrono::steady_clock::now();
                for (std::size_t at = 0; at < buffer[0].size(); at += 512)
                {
                    const int n = static_cast<int> (std::min<std::size_t> (512, buffer[0].size() - at));
                    float* p[] = { buffer[0].data() + at, buffer[1].data() + at };
                    chain.process (p, 2, n);
                }
                best = std::min (best, std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
            }
            out << "| " << name << " | " << fixed (100.0 * best / seconds, 2) << " % |\n";
        };

        for (int os : { 1, 2, 4, 8, 16, 32 })
            for (int tp : { 0, 8 })
            {
                auto s = styleSettings ("Clear");
                s.oversampling = os;
                s.truePeak = tp > 0;
                row (modeName (s), s);
            }
        row ("4× oversampling, true peak 8×, Forward style (clipper on)", styleSettings ("Forward"));
        row ("4× oversampling, true peak 8×, Dense style (slow stage on)", styleSettings ("Dense"));
        {
            auto s = styleSettings ("Clear");
            s.finePeaks = true;
            row ("4× oversampling, true peak 8×, fine peaks", s);
        }
        for (int tp : { 8, 16 })
        {
            auto s = styleSettings ("Clear");
            s.truePeakFactor = tp;
            s.tightTruePeak = true;
            row (modeName (s), s);
        }
        {
            auto s = styleSettings ("Clear");
            s.truePeakFactor = 16;
            row (modeName (s), s);
        }
        {
            auto s = styleSettings ("Clear");
            s.dcFilter = true;
            row (modeName (s), s);
        }
        row ("4× oversampling, true peak 8×, Rounded style (clipper takes most peaks)", styleSettings ("Rounded"));
        row ("4× oversampling, true peak 8×, Wide style (stereo link 50 %)", styleSettings ("Wide"));
        {
            auto s = styleSettings ("Wide");
            s.steadyLink = 1.0;
            row ("4× oversampling, true peak 8×, Wide style, steady link 100 %", s);
        }
        {
            auto s = styleSettings ("Clear");
            s.lookaheadSeconds = 0.0015;
            row (modeName (s), s);
        }
        for (bool keyLowEnd : { false, true })
        {
            // External key on: the key is the material itself, reversed in time (as loud, unrelated).
            auto s = styleSettings ("Clear");
            s.keyLowEnd = keyLowEnd;
            LimiterChain chain;
            chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
            chain.setSettings (s);
            Buffer key = material;
            for (auto& channel : key)
                std::reverse (channel.begin(), channel.end());
            double best = 1.0e30;
            for (int run = 0; run < 3; ++run)
            {
                auto buffer = material;
                const auto start = std::chrono::steady_clock::now();
                runWithKey (chain, buffer, &key);
                best = std::min (best, std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
            }
            out << "| 4× oversampling, true peak 8×, Key Input on (an unrelated key)" << (keyLowEnd ? ", Key Low End on" : "")
                << " | " << fixed (100.0 * best / seconds, 2) << " % |\n";
        }
        {
            // The plug-in's Distortion readout runs beside the chain, on the input and the master.
            keel::DistortionMeter meter;
            meter.prepare (sampleRate, 2);
            double best = 1.0e30;
            for (int run = 0; run < 3; ++run)
            {
                const auto start = std::chrono::steady_clock::now();
                for (std::size_t at = 0; at < material[0].size(); at += 512)
                {
                    const int n = static_cast<int> (std::min<std::size_t> (512, material[0].size() - at));
                    const float* p[] = { material[0].data() + at, material[1].data() + at };
                    meter.process (p, p, 2, n);
                }
                best = std::min (best, std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
            }
            out << "| Distortion readout alone (plug-in meter, beside any mode) | " << fixed (100.0 * best / seconds, 2) << " % |\n";
        }
        out << "\n";
    }

    //==========================================================================
    /** Runs audio through `chain` in 512-sample blocks with `key` beside it (nullptr: no key). */
    void runWithKey (LimiterChain& chain, Buffer& audio, const Buffer* key)
    {
        const std::size_t total = audio[0].size();
        for (std::size_t at = 0; at < total; at += 512)
        {
            const int n = static_cast<int> (std::min<std::size_t> (512, total - at));
            float* p[16];
            const float* k[16];
            for (std::size_t ch = 0; ch < audio.size(); ++ch)
                p[ch] = audio[ch].data() + at;
            if (key != nullptr)
            {
                for (std::size_t ch = 0; ch < key->size(); ++ch)
                    k[ch] = (*key)[ch].data() + at;
                chain.process (p, static_cast<int> (audio.size()), n, k, static_cast<int> (key->size()));
            }
            else
            {
                chain.process (p, static_cast<int> (audio.size()), n);
            }
        }
    }

    void keySection()
    {
        out << "## External key\n\n"
            << "Key Input (new, off by default): the limiter also listens to a second signal, the key, from the host's side-chain. "
            << "The slow stage reads the larger of the two levels and turns the key down with the audio; the key then goes through "
            << "its own copy of the oversampling filters, and the fast stage takes the lower of the gain the audio needs and the gain "
            << "the key would need. The key only ever adds gain reduction, and the clipper and safety stage never see it, so the "
            << "ceiling holds whatever the key does. Latency is unchanged.\n\n";

        // Ceiling, with an unrelated torture key.
        out << "Ceiling with an unrelated key: torture audio and an independent torture key (both up to +30 dB over full scale), "
            << "Key Gain −3 dB, 44.1 kHz, 10 s per mode, ceiling −1 dB; true peak on a 32× grid.\n\n"
            << "| Mode | Max sample peak (dB) | Sample overs | Max true peak (dB) | True-peak overs |\n|---|---|---|---|---|\n";
        const double sampleRate = 44100.0;
        std::vector<std::pair<std::string, LimiterChain::Settings>> modes;
        for (int os : { 1, 4, 32 })
            for (int tp : { 0, 8 })
            {
                auto s = styleSettings ("Clear");
                s.oversampling = os;
                s.truePeak = tp > 0;
                modes.emplace_back ("Clear, " + modeName (s), s);
            }
        for (const char* style : { "Dense", "Rounded" })
            modes.emplace_back (std::string (style) + ", " + modeName (styleSettings (style)), styleSettings (style));
        {
            auto s = styleSettings ("Clear");
            s.tightTruePeak = true;
            modes.emplace_back ("Clear, " + modeName (s), s);
        }
        for (int os : { 1, 4, 32 })
        {
            // Key Low End: the hold timed from the key's bass only widens the minimum window.
            auto s = styleSettings ("Clear");
            s.oversampling = os;
            s.keyLowEnd = true;
            modes.emplace_back ("Clear, " + modeName (s) + ", Key Low End", s);
        }
        {
            auto s = styleSettings ("Rounded");
            s.keyLowEnd = true;
            modes.emplace_back ("Rounded, " + modeName (s) + ", Key Low End", s);
        }
        for (auto& [name, s] : modes)
        {
            s.keyGain = std::pow (10.0, -3.0 / 20.0);
            LimiterChain chain;
            chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
            chain.setSettings (s);
            std::mt19937 random (static_cast<unsigned> (s.oversampling * 17 + s.truePeak + static_cast<int> (100 * s.ride + 10 * s.clipBalance)));
            auto audio = keel::test::makeTorture (2, static_cast<int> (10.0 * sampleRate), sampleRate, random);
            auto key = keel::test::makeTorture (2, static_cast<int> (10.0 * sampleRate), sampleRate, random);
            keel::test::appendSilence (audio, 4000);
            keel::test::appendSilence (key, 4000);
            runWithKey (chain, audio, &key);

            const auto ceiling = static_cast<float> (s.ceiling);
            long overs = 0;
            for (const auto& channel : audio)
                for (float v : channel)
                    overs += std::abs (v) > ceiling ? 1 : 0;
            out << "| " << name << " | " << db (keel::test::samplePeak (audio) / ceiling, 3) << " | " << overs << " | ";
            check (overs == 0, "sample overs with a key in " + name);
            if (s.truePeak)
            {
                const float tp = truePeakOf (audio, 32);
                out << db (tp / ceiling, 3) << " | " << (tp > ceiling * 1.0000115f ? "**yes**" : "0") << " |\n";
                check (tp <= ceiling * 1.0000115f, "true-peak overs with a key in " + name);
            }
            else
            {
                out << "n/a | n/a |\n";
            }
        }
        out << "\n";

        // The audio as its own key: bit for bit what the chain does without one.
        out << "The audio as its own key (torture material, 10 s): bit for bit the same output as no key when the key hears "
            << "what the audio's own detection hears: no clipper between the input and the fast stage, region weights and M/S "
            << "link neutral, stereo link 100 % (the key counts full-band and turns every channel down together). The key is "
            << "turned down by the same ride and filtered by the same filters. A silent key is the same as none in every mode.\n\n"
            << "| Mode | Audio as key: identical | Silent key: identical |\n|---|---|---|\n";
        for (double ride : { 0.0, 0.4 })
            for (int os : { 1, 4, 32 })
            {
                auto s = styleSettings ("Clear");
                s.oversampling = os;
                s.ride = ride;
                std::mt19937 random (static_cast<unsigned> (os * 5 + 3));
                const auto input = keel::test::makeTorture (2, static_cast<int> (10.0 * sampleRate), sampleRate, random);
                const auto silence = keel::test::makeBuffer (2, static_cast<int> (input[0].size()));
                Buffer plain = input, self = input, silent = input;
                for (auto* run : { &plain, &self, &silent })
                {
                    LimiterChain chain;
                    chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
                    chain.setSettings (s);
                    runWithKey (chain, *run, run == &plain ? nullptr : (run == &self ? &input : &silence));
                }
                const bool sameSelf = plain == self, sameSilent = plain == silent;
                out << "| Clear" << (ride > 0.0 ? ", ride 40 %" : "") << ", " << modeName (s) << " | " << (sameSelf ? "yes" : "**no**")
                    << " | " << (sameSilent ? "yes" : "**no**") << " |\n";
                check (sameSelf && sameSilent, "key identity");
            }
        for (const char* style : { "Steady Bass", "Wide", "Rounded" })
        {
            // Not identical by design (weighted or unlinked detection, or a clipper); the silent key still is.
            const auto s = styleSettings (style);
            std::mt19937 random (41);
            const auto input = keel::test::makeTorture (2, static_cast<int> (10.0 * sampleRate), sampleRate, random);
            const auto silence = keel::test::makeBuffer (2, static_cast<int> (input[0].size()));
            Buffer plain = input, self = input, silent = input;
            for (auto* run : { &plain, &self, &silent })
            {
                LimiterChain chain;
                chain.prepare (sampleRate, 2, 512, 0.005, 0.1);
                chain.setSettings (s);
                runWithKey (chain, *run, run == &plain ? nullptr : (run == &self ? &input : &silence));
            }
            const bool sameSilent = plain == silent;
            out << "| " << style << ", " << modeName (s) << " | no (by design) | " << (sameSilent ? "yes" : "**no**") << " |\n";
            check (sameSilent && keel::test::samplePeak (self) <= static_cast<float> (s.ceiling), std::string ("silent key in ") + style);
        }
        out << "\n";

        // Linking two stems: each limited on its own, then each keyed by their sum.
        out << "Two stems limited by two instances, as when a drum bus and a music bus are limited separately and summed: the "
            << "drum loop and a sustained sum of sines (16 kHz band, music-like) a little quieter, at levels where their sum is "
            << "6 dB over the ceiling, the drums alone a few dB over and the music alone under. *Gain mismatch* is the difference "
            << "between the two instances' gains, sample by sample (0 dB: they move as one, so the stems keep their balance). "
            << "Keyed, each instance hears the sum of both stems; with Key Low End (new, off by default) each instance's low-end "
            << "hold also times itself from the key's bass, not its own stem's. Clear style otherwise, 48 kHz, 8 s.\n\n"
            << "| Instances | Drums gain reduction, max (dB) | Music gain reduction, max (dB) | Gain mismatch, max (dB) | Gain mismatch, mean while limiting (dB) | Sum of the two outputs, max sample peak (dB re ceiling) |\n"
            << "|---|---|---|---|---|---|\n";
        {
            const double rate = 48000.0;
            const int length = static_cast<int> (rate * 8.0);
            auto drums = keel::test::makeDrumLoop (2, length, rate);
            std::mt19937 random (29);
            auto music = keel::test::makeBandLimited (2, length, rate, 16000.0, 1.0, random);
            scale (music, 0.6 / keel::test::samplePeak (music));
            auto sum = drums;
            for (std::size_t ch = 0; ch < 2; ++ch)
                for (std::size_t n = 0; n < sum[ch].size(); ++n)
                    sum[ch][n] += music[ch][n];
            const double drive = 2.0 * styleSettings ("Clear").ceiling / keel::test::samplePeak (sum); // the sum 6 dB over
            scale (drums, drive);
            scale (music, drive);
            scale (sum, drive);

            for (int keyed : { 0, 1, 2 })
            {
                auto s = styleSettings ("Clear");
                s.keyLowEnd = keyed == 2;
                Buffer outDrums = drums, outMusic = music;
                std::vector<float> gainDrums, gainMusic;
                for (auto* stem : { &outDrums, &outMusic })
                {
                    LimiterChain chain;
                    chain.prepare (rate, 2, 512, 0.005, 0.1);
                    chain.setSettings (s);
                    const int latency = chain.getLatencySamples();
                    auto key = sum;
                    keel::test::appendSilence (*stem, latency);
                    keel::test::appendSilence (key, latency);
                    auto& gains = stem == &outDrums ? gainDrums : gainMusic;
                    // One sample at a time, to read each sample's gain.
                    for (std::size_t n = 0; n < (*stem)[0].size(); ++n)
                    {
                        float* p[] = { (*stem)[0].data() + n, (*stem)[1].data() + n };
                        const float* k[] = { key[0].data() + n, key[1].data() + n };
                        if (keyed > 0)
                            chain.process (p, 2, 1, k, 2);
                        else
                            chain.process (p, 2, 1);
                        gains.push_back (chain.getCurrentGain());
                    }
                    for (auto& channel : *stem)
                        channel.erase (channel.begin(), channel.begin() + latency);
                    check (keel::test::samplePeak (*stem) <= static_cast<float> (s.ceiling), "stem ceiling");
                }

                double worstDrums = 0.0, worstMusic = 0.0, worstMismatch = 0.0, mismatchSum = 0.0;
                long limiting = 0;
                for (std::size_t n = static_cast<std::size_t> (rate); n + edgeSamples < gainDrums.size(); ++n)
                {
                    const double d = -20.0 * std::log10 (gainDrums[n]), m = -20.0 * std::log10 (gainMusic[n]);
                    worstDrums = std::max (worstDrums, d);
                    worstMusic = std::max (worstMusic, m);
                    worstMismatch = std::max (worstMismatch, std::abs (d - m));
                    if (d > 0.01 || m > 0.01)
                    {
                        mismatchSum += std::abs (d - m);
                        ++limiting;
                    }
                }

                float sumPeak = 0.0f;
                for (std::size_t ch = 0; ch < 2; ++ch)
                    for (std::size_t n = static_cast<std::size_t> (rate); n + edgeSamples < outDrums[ch].size(); ++n)
                        sumPeak = std::max (sumPeak, std::abs (outDrums[ch][n] + outMusic[ch][n]));

                out << "| " << (keyed == 0 ? "Each on its own" : (keyed == 1 ? "Keyed by the sum of both stems" : "Keyed by the sum, Key Low End on"))
                    << " | " << fixed (worstDrums, 1) << " | "
                    << fixed (worstMusic, 1) << " | " << fixed (worstMismatch, 2) << " | " << fixed (mismatchSum / std::max (limiting, 1L), 2)
                    << " | " << db (sumPeak / s.ceiling, 2) << " |\n";
            }
        }
        out << "\n";
    }

    //==========================================================================
    void clipperSection()
    {
        out << "## Clipper aliasing\n\n"
            << "A 5 kHz sine 6 dB over the clipper's threshold, hard knee; everything that isn't the tone or its harmonics, "
            << "relative to the tone (lower is better). Method: `docs/measurements/clipper-aliasing.md`. "
            << "Keel uses second-order ADAA; Exact clip (an option, off by default) computes it in closed form at every factor, "
            << "as 32× always does.\n\n"
            << "| Oversampling | Plain clip | ADAA order 1 | ADAA order 2 | ADAA order 2, Exact clip |\n|---|---|---|---|---|\n";
        const double amplitude = 2.0;
        for (int factor : { 1, 2, 4, 8, 16, 32 })
        {
            const double plain = keel::test::aliasingDb (0, factor, 0.0, keel::test::testBin, amplitude);
            const double first = keel::test::aliasingDb (1, factor, 0.0, keel::test::testBin, amplitude);
            const double second = keel::test::aliasingDb (2, factor, 0.0, keel::test::testBin, amplitude);
            const double exact = keel::test::aliasingDb (2, factor, 0.0, keel::test::testBin, amplitude, true);
            out << "| " << factor << "× | " << fixed (plain, 1) << " dB | " << fixed (first, 1) << " dB | " << fixed (second, 1) << " dB | "
                << fixed (exact, 1) << " dB |\n";
            check (first < plain && second < first, "ADAA ordering at " + std::to_string (factor) + "×");
            check (exact <= second + 0.5, "Exact clip no worse at " + std::to_string (factor) + "×");
        }

        out << "\nWith a knee, where the 16× column is limited by rounding (order 2, 6 dB over):\n\n"
            << "| Knee | 8× | 8×, Exact clip | 16× | 16×, Exact clip |\n|---|---|---|---|---|\n";
        for (double knee : { 0.5, 1.0 })
        {
            out << "| " << fixed (100.0 * knee, 0) << " % |";
            for (int factor : { 8, 16 })
                for (bool exact : { false, true })
                    out << " " << fixed (keel::test::aliasingDb (2, factor, knee, keel::test::testBin, amplitude, exact), 1) << " dB |";
            out << "\n";
        }
        out << "\n";
    }

    //==========================================================================
    void meterSection()
    {
        out << "## Meters (EBU Tech 3341 and 3342)\n\n"
            << "Every minimum-requirements case of EBU Tech 3341 v4.0 and Tech 3342 v4 (both November 2023) that the documents define "
            << "as a signal, generated here (`tests/EbuCases.h`) and read by Keel's meter: 1 kHz stereo tones at per-channel peak levels "
            << "unless stated. Not run: Tech 3341 cases 7 and 8 and Tech 3342 cases 5 and 6, which are EBU's own programme recordings. "
            << "Where a case has several readings (every update, each of 20 files, each of 20 tones) the one furthest from expectation is shown. "
            << "*100 ms only* is what the maximum cases read from the 100 ms updates alone, without the meter's 10 ms steps for its maxima. "
            << "The unit tests run every case at 44.1, 48 and 96 kHz too.\n\n";

        for (const double sampleRate : { 48000.0, 44100.0, 96000.0 })
        {
            const auto results = keel::test::ebu::runAll (sampleRate);
            int passed = 0;
            double worstLoudness = 0.0, worstPeak = 0.0;
            for (const auto& r : results)
            {
                passed += r.passed() ? 1 : 0;
                const double error = std::abs (r.measured - r.expected);
                (r.unit == "dBTP" ? worstPeak : worstLoudness) = std::max (r.unit == "dBTP" ? worstPeak : worstLoudness, r.unit == "LU" ? 0.0 : error);
                check (r.passed(), "meter: Tech " + r.standard + " case " + r.caseNumber + " " + r.reading + " at " + fixed (sampleRate / 1000.0, 1) + " kHz");
            }

            if (sampleRate != 48000.0)
            {
                out << "At " << fixed (sampleRate / 1000.0, 1) << " kHz: " << passed << " of " << results.size()
                    << " pass; worst loudness error " << fixed (worstLoudness, 2) << " LU, worst true-peak error " << fixed (worstPeak, 2) << " dB.\n\n";
                continue;
            }

            out << "At 48 kHz (EBU's rate): **" << passed << " of " << results.size() << " pass**; worst loudness error "
                << fixed (worstLoudness, 2) << " LU, worst true-peak error " << fixed (worstPeak, 2) << " dB.\n\n"
                << "| Tech | Case | Signal | Reading | Expected | Measured | 100 ms only | Tolerance | Result |\n|---|---|---|---|---|---|---|---|---|\n";
            for (const auto& r : results)
            {
                const std::string tolerance = r.above == r.below ? "±" + fixed (r.above, 1) : "+" + fixed (r.above, 1) + " / −" + fixed (r.below, 1);
                out << "| " << r.standard << " | " << r.caseNumber << " | " << r.signal << " | " << r.reading << " | "
                    << fixed (r.expected, 2) << " " << r.unit << " | " << fixed (r.measured, 2) << " " << r.unit << " | "
                    << (std::isnan (r.hopOnly) ? std::string ("") : fixed (r.hopOnly, 2) + " " + r.unit) << " | " << tolerance << " | "
                    << (r.passed() ? "pass" : "**fail**") << " |\n";
            }
            out << "\n";

            // Cases 20-23: how far the generated burst itself sits under 0 dBFS after its low-pass,
            // and how far its samples sit under that (what the meter has to find between them).
            out << "Cases 20–23: the burst, low-passed at four times the rate before every fourth sample is kept, itself peaks at ";
            for (int offset = 0; offset < 4; ++offset)
            {
                double ownPeak = 0.0;
                const auto x = keel::test::ebu::truePeakBurst (sampleRate, offset, &ownPeak);
                float samplePeak = 0.0f;
                for (const float v : x.front())
                    samplePeak = std::max (samplePeak, std::abs (v));
                if (offset == 0)
                {
                    double worstFromOwn = 0.0;
                    for (const auto& r : results)
                        if (r.unit == "dBTP" && std::stoi (r.caseNumber) >= 20)
                            worstFromOwn = std::max (worstFromOwn, std::abs (r.measured - ownPeak));
                    out << fixed (ownPeak, 2) << " dB, and the meter reads within " << fixed (worstFromOwn, 2)
                        << " dB of that at every offset; its samples peak at ";
                }
                out << fixed (20.0 * std::log10 (samplePeak), 2) << (offset < 3 ? " / " : " dB at offsets 0 / 1 / 2 / 3.\n\n");
            }
        }
    }

    //==========================================================================
    void deliverySection()
    {
        out << "## Delivery check\n\n"
            << "The meter-only Delivery Check (`source/engine/DeliverySpec.h`; off by default, never changes the audio) applied "
            << "to the drum loop above, metered with Keel's own BS.1770 meter. *Streaming master*: 8 dB into Clear, ceiling −1 dB, and the same into a −2 dB ceiling. "
            << "*Broadcast master*: Clear with a −2 dB ceiling, the loop's level set so the input reads −24 LUFS. A spec passes "
            << "when integrated loudness is inside its window and true peak is at or under its limit, both as displayed (0.1 dB). "
            << "Spotify reports loudness (it normalises) and only checks true peak. *Custom* is the check's user-set choice "
            << "(`delivery::custom`), here set to an example client spec of −12 LUFS ±0.5 LU and −1 dBTP.\n\n"
            << "| Master | Integrated | True peak |";
        std::vector<keel::DeliverySpec> checked (keel::delivery::specs.begin(), keel::delivery::specs.end());
        checked.push_back (keel::delivery::custom (-12.0, 0.5, -1.0));
        for (const auto& spec : checked)
            out << " " << spec.name << " |";
        out << "\n|---|---|---|";
        for (std::size_t i = 0; i < checked.size(); ++i)
            out << "---|";
        out << "\n";

        const double sampleRate = 48000.0;
        const auto dry = keel::test::makeDrumLoop (2, static_cast<int> (sampleRate * 8), sampleRate);
        auto meterOf = [&] (const Buffer& buffer)
        {
            keel::LoudnessMeter meter;
            meter.prepare (sampleRate, 2);
            const float* p[] = { buffer[0].data(), buffer[1].data() };
            meter.process (p, 2, static_cast<int> (buffer[0].size()));
            return std::pair { meter.getIntegrated(), meter.getTruePeakDb() };
        };
        auto row = [&] (const std::string& name, const Buffer& output)
        {
            const auto [lufs, tp] = meterOf (output);
            out << "| " << name << " | " << fixed (lufs, 1) << " LUFS | " << fixed (tp, 1) << " dBTP |";
            std::vector<bool> passes;
            for (const auto& spec : checked)
            {
                const auto v = keel::delivery::check (spec, lufs, tp);
                passes.push_back (v.complies());
                std::string cell = v.complies() ? "pass" : "**fail**";
                if (v.loudness == keel::delivery::Loudness::tooLoud)
                    cell += ", " + fixed (v.offsetLu, 1) + " LU loud";
                else if (v.loudness == keel::delivery::Loudness::tooQuiet)
                    cell += ", " + fixed (-v.offsetLu, 1) + " LU quiet";
                if (! v.truePeakOk)
                    cell += ", TP " + fixed (-v.truePeakMarginDb, 1) + " dB over";
                out << " " << cell << " |";
            }
            out << "\n";
            return passes;
        };

        {
            const auto s = styleSettings ("Clear");
            auto input = dry;
            scale (input, s.ceiling * std::pow (10.0, 8.0 / 20.0));
            const auto passes = row ("Streaming master", processAligned (s, input, sampleRate));
            check (passes[5], "streaming master meets the example Custom spec (-12 LUFS +-0.5 LU, -1 dBTP)");
        }
        {
            // The same drive into a −2 dB ceiling: what Spotify asks of masters louder than −14 LUFS.
            auto s = styleSettings ("Clear");
            s.ceiling = std::pow (10.0, -2.0 / 20.0);
            auto input = dry;
            scale (input, s.ceiling * std::pow (10.0, 8.0 / 20.0));
            const auto passes = row ("Streaming master, ceiling −2 dB", processAligned (s, input, sampleRate));
            check (passes[3], "a loud master at a -2 dB ceiling meets Spotify's -2 dBTP");
        }
        {
            auto s = styleSettings ("Clear");
            s.ceiling = std::pow (10.0, -2.0 / 20.0);
            auto input = dry;
            scale (input, std::pow (10.0, (-24.0 - keel::test::integratedLufs (dry, sampleRate)) / 20.0));
            const auto passes = row ("Broadcast master", processAligned (s, input, sampleRate));
            check (passes[0] && passes[1] && passes[2], "broadcast master meets EBU R 128 and both ATSC A/85 checks");
            check (passes[4], "broadcast master meets ARIB TR-B32");
            check (! passes[5], "broadcast master fails the example Custom spec (12 LU quiet)");
        }
        out << "\n";
    }

    //==========================================================================
    void ditherSection()
    {
        out << "## Dither\n\n"
            << "Noise floor on digital silence (RMS, unweighted, 48 kHz). TPDF dither plus rounding is half an LSB RMS in theory.\n\n"
            << "| Word length | Shaping | Measured | Theory (flat) |\n|---|---|---|---|\n";
        for (int bits : { 16, 24 })
            for (bool shaping : { false, true })
            {
                keel::Dither dither;
                dither.setBits (bits);
                dither.setShaping (shaping);
                std::vector<float> x (480000, 0.0f);
                float* p[] = { x.data() };
                dither.process (p, 1, static_cast<int> (x.size()), 1.0);
                double sum = 0.0;
                for (float v : x)
                    sum += static_cast<double> (v) * v;
                const double rms = std::sqrt (sum / static_cast<double> (x.size()));
                const double theory = 0.5 * keel::Dither::lsbFor (bits);
                out << "| " << bits << "-bit | " << (shaping ? "on" : "off") << " | " << db (rms, 1) << " dBFS | " << db (theory, 1) << " dBFS |\n";
                if (! shaping)
                    check (std::abs (20.0 * std::log10 (rms / theory)) < 0.3, "dither noise level at " + std::to_string (bits) + " bits");
            }
        out << "\n";

        out << "### Noise shapes, 16-bit\n\n"
            << "Noise floor on digital silence, RMS in dBFS: unweighted, A-weighted (IEC 61672-1) and ITU-R BS.468-weighted "
            << "(table values, 0 dB at 1 kHz; the weighting made for how audible noise is). Lower is quieter. Hearing follows the "
            << "threshold of hearing, so it moves noise above about 15 kHz, where A-weighting still counts it and 468 mostly doesn't.\n\n"
            << "| Rate | Shape | Unweighted | A-weighted | ITU-R 468 | 468 vs flat |\n|---|---|---|---|---|---|\n";
        for (double rate : { 44100.0, 48000.0, 96000.0 })
        {
            double flat468 = 0.0, gentle468 = 0.0;
            for (auto shape : { keel::Dither::Shape::flat, keel::Dither::Shape::gentle, keel::Dither::Shape::hearing })
            {
                keel::Dither dither;
                dither.prepare (rate);
                dither.setBits (16);
                dither.setShape (shape);
                std::vector<float> x (8 * keel::test::imdFftSize, 0.0f);
                float* p[] = { x.data() };
                dither.process (p, 1, static_cast<int> (x.size()), 1.0);
                const auto levels = keel::test::noiseLevels (x, rate);
                if (shape == keel::Dither::Shape::flat)
                    flat468 = levels.itu468;
                if (shape == keel::Dither::Shape::gentle)
                    gentle468 = levels.itu468;
                const char* name = shape == keel::Dither::Shape::flat ? "flat" : shape == keel::Dither::Shape::gentle ? "gentle" : "hearing";
                out << "| " << fixed (rate / 1000.0, 1) << " kHz | " << name << " | " << fixed (levels.unweighted, 1) << " | "
                    << fixed (levels.aWeighted, 1) << " | " << fixed (levels.itu468, 1) << " | " << fixed (levels.itu468 - flat468, 1) << " dB |\n";
                if (shape == keel::Dither::Shape::hearing)
                    check (levels.itu468 < gentle468 - 3.0, "hearing noise shape lowers the 468-weighted floor past gentle");
            }
        }
        out << "\n";
    }

    //==========================================================================
    /** Writes `buffer` as a 32-bit float WAV (little-endian hosts, as every CI runner is). */
    bool writeWav (const std::string& file, const Buffer& buffer, double sampleRate)
    {
        std::ofstream wav (file, std::ios::binary);
        auto u32 = [&wav] (std::uint32_t v) { wav.write (reinterpret_cast<const char*> (&v), 4); };
        auto u16 = [&wav] (std::uint16_t v) { wav.write (reinterpret_cast<const char*> (&v), 2); };
        const auto channels = static_cast<std::uint16_t> (buffer.size());
        const auto frames = static_cast<std::uint32_t> (buffer[0].size());
        const std::uint32_t dataBytes = frames * channels * 4u;
        const auto rate = static_cast<std::uint32_t> (sampleRate);

        wav.write ("RIFF", 4);
        u32 (36u + dataBytes);
        wav.write ("WAVEfmt ", 8);
        u32 (16u);
        u16 (3u); // IEEE float
        u16 (channels);
        u32 (rate);
        u32 (rate * channels * 4u);
        u16 (static_cast<std::uint16_t> (channels * 4u));
        u16 (32u);
        wav.write ("data", 4);
        u32 (dataBytes);
        for (std::uint32_t n = 0; n < frames; ++n)
            for (const auto& channel : buffer)
                wav.write (reinterpret_cast<const char*> (&channel[n]), 4);
        return static_cast<bool> (wav);
    }

    /** Renders reference/processed WAV pairs for an objective perceptual score
        (tools/measure/visqol_section.py; ViSQOL audio mode, 48 kHz) and lists them in
        `dir`/pairs.tsv as row, signal, reference, processed. The reference is the
        input simply scaled to the ceiling; ViSQOL matches levels itself, so the score
        is about what limiting changed, not how much louder it made the track. */
    void renderListeningPairs (const std::string& dir)
    {
        std::filesystem::create_directories (dir);
        std::ofstream list (dir + "/pairs.tsv");
        const double sampleRate = 48000.0;
        const int length = static_cast<int> (sampleRate * 8);

        struct Row
        {
            std::string label;
            std::string style;
            double overDb;
            bool finePeaks = false, tight = false, clipOnly = false, same = false;
            double lookaheadSeconds = 0.0;
        };
        const std::vector<Row> rows {
            { "Reference against itself", "Clear", 0.0, false, false, false, true },
            { "Hard clip at the ceiling, no limiter, 8 dB over", "Clear", 8.0, false, false, true },
            { "Clear, 4 dB over", "Clear", 4.0 },
            { "Clear, 8 dB over", "Clear", 8.0 },
            { "Clear, 12 dB over", "Clear", 12.0 },
            { "Dense, 8 dB over", "Dense", 8.0 },
            { "Punch, 8 dB over", "Punch", 8.0 },
            { "Steady Bass, 8 dB over", "Steady Bass", 8.0 },
            { "Forward, 8 dB over", "Forward", 8.0 },
            { "Wide, 8 dB over", "Wide", 8.0 },
            { "Clear + Fine peaks, 8 dB over", "Clear", 8.0, true },
            { "Clear + Tight true peak, 8 dB over", "Clear", 8.0, false, true },
            { "Rounded, 8 dB over", "Rounded", 8.0 },
            { "Rounded, 12 dB over", "Rounded", 12.0 },
            // Drive found per signal so the loudness gained equals Clear's at 8 dB over.
            { "Rounded at Clear's 8 dB loudness gained", "Rounded", -1.0 },
            { "Clear + Lookahead 1.5 ms, 8 dB over", "Clear", 8.0, false, false, false, false, 0.0015 },
        };

        int index = 0;
        // Appended signals keep earlier pairs' file names and scores.
        for (const char* signal : { "drum loop", "mix", "sustained" })
        {
            const std::string name (signal);
            const auto dry = name == "mix"         ? keel::test::makeMix (2, length, sampleRate)
                           : name == "sustained"   ? keel::test::makeSustained (2, length, sampleRate)
                                                   : keel::test::makeDrumLoop (2, length, sampleRate);
            for (const auto& row : rows)
            {
                auto s = styleSettings (row.style);
                s.finePeaks = row.finePeaks;
                s.tightTruePeak = row.tight;
                s.lookaheadSeconds = row.lookaheadSeconds;

                auto reference = dry;
                scale (reference, s.ceiling);
                const double over = row.overDb >= 0.0 ? row.overDb
                                                      : driveForLoudness (row.style, dry, loudnessGained ("Clear", dry, 8.0, sampleRate), sampleRate);
                auto input = dry;
                scale (input, s.ceiling * std::pow (10.0, over / 20.0));

                Buffer output;
                if (row.same)
                    output = reference;
                else if (row.clipOnly)
                {
                    output = input;
                    for (auto& channel : output)
                        for (auto& v : channel)
                            v = std::clamp (v, -static_cast<float> (s.ceiling), static_cast<float> (s.ceiling));
                }
                else
                {
                    output = processAligned (s, input, sampleRate);
                    check (keel::test::samplePeak (output) <= static_cast<float> (s.ceiling), "ceiling in listening pair " + row.label);
                }
                for (auto* b : { &reference, &output })
                    for (auto& channel : *b)
                        channel.resize (static_cast<std::size_t> (length - edgeSamples));

                const std::string ref = "ref-" + std::to_string (index) + ".wav", deg = "out-" + std::to_string (index) + ".wav";
                check (writeWav (dir + "/" + ref, reference, sampleRate) && writeWav (dir + "/" + deg, output, sampleRate), "writing " + ref);
                list << row.label << '\t' << signal << '\t' << ref << '\t' << deg << '\n';
                ++index;
            }
        }
    }

    //==========================================================================
    void aimSinglePass (const keel::LimiterChain::Settings& s, double sampleRate);

    void aimSection()
    {
        out << "## Aim\n\n"
            << "Aim (new, off by default) moves Input until the master's integrated loudness reaches a target, then holds "
            << "(`source/engine/LoudnessAim.h`). It keeps the input's momentary loudness (before the Input gain) per 0.5 dB bin, "
            << "and what the limiter does to the loudness per 0.5 dB bin of drive (input plus Input gain); every 2 s it predicts "
            << "the master's integrated loudness over everything heard so far at any gain, and solves for the target, so a "
            << "section only moves the answer by its share of the song. Each run below loops "
            << "the song (six passes for the sectioned songs) "
            << "from Input 0 dB with Aim on, as the plug-in does (one step per 100 ms hop, applied from the next hop); "
            << "the master's integrated loudness is measured over the second half of the run. The ideal Input is found "
            << "separately by bisection at a fixed gain. Clear, 44.1 kHz, ceiling −1 dB, true peak 8×.\n\n"
            << "| Song | Target (LUFS) | Run (s) | On target after (s) | Input found (dB) | Ideal Input (dB) | Master, second half (LUFS) | Error (LU) | Max sample peak (dB) |\n"
            << "|---|---|---|---|---|---|---|---|---|\n";

        const double sampleRate = 44100.0;
        const auto s = styleSettings ("Clear");
        auto atCeiling = [&s] (keel::test::Buffer song)
        {
            scale (song, s.ceiling);
            return song;
        };
        const auto drums = atCeiling (keel::test::makeDrumLoop (2, static_cast<int> (sampleRate * 8), sampleRate));
        const auto mix = atCeiling (keel::test::makeMix (2, static_cast<int> (sampleRate * 8), sampleRate));
        // A quiet 16 s verse (the mix, 10.5 dB down) and a loud 16 s chorus (the drum loop, 0.9 dB down).
        keel::test::Buffer sections (2);
        {
            const auto verse = keel::test::makeMix (2, static_cast<int> (sampleRate * 16), sampleRate, 3);
            const auto chorus = keel::test::makeDrumLoop (2, static_cast<int> (sampleRate * 16), sampleRate, 4);
            for (std::size_t ch = 0; ch < 2; ++ch)
            {
                for (float v : verse[ch])
                    sections[ch].push_back (0.3f * v);
                for (float v : chorus[ch])
                    sections[ch].push_back (0.9f * v);
            }
        }

        // A song with sections that a short window would chase: a quiet sustained intro fading in, a verse, a loud
        // chorus, a breakdown of held tones (no drums), a last chorus with the full mix, and an outro fading out (72 s).
        keel::test::Buffer arranged (2);
        {
            const auto seconds = [sampleRate] (double t) { return static_cast<int> (sampleRate * t); };
            auto add = [&arranged, sampleRate] (const keel::test::Buffer& part, double gain, double fadeIn, double fadeOut)
            {
                const auto n = part[0].size();
                for (std::size_t ch = 0; ch < 2; ++ch)
                    for (std::size_t i = 0; i < n; ++i)
                    {
                        double g = gain;
                        if (fadeIn > 0.0)
                            g *= std::min (1.0, static_cast<double> (i) / (fadeIn * sampleRate));
                        if (fadeOut > 0.0)
                            g *= std::min (1.0, static_cast<double> (n - i) / (fadeOut * sampleRate));
                        arranged[ch].push_back (static_cast<float> (g * part[ch][i]));
                    }
            };
            add (keel::test::makeSustained (2, seconds (8.0), sampleRate), 0.25, 2.0, 0.0);  // intro
            add (keel::test::makeMix (2, seconds (16.0), sampleRate, 3), 0.3, 0.0, 0.0);      // verse
            add (keel::test::makeDrumLoop (2, seconds (16.0), sampleRate, 4), 0.9, 0.0, 0.0); // chorus
            add (keel::test::makeSustained (2, seconds (8.0), sampleRate), 0.2, 0.0, 0.0);   // breakdown
            add (keel::test::makeMix (2, seconds (16.0), sampleRate, 5), 0.9, 0.0, 0.0);      // last chorus
            add (keel::test::makeSustained (2, seconds (8.0), sampleRate), 0.25, 0.0, 6.0);  // outro
            scale (arranged, s.ceiling);
        }

        struct Case
        {
            const char* name;
            const keel::test::Buffer* song;
            double target, seconds;
        };
        const Case cases[] = { { "Drum loop", &drums, -14.0, 40.0 }, { "Drum loop", &drums, -11.0, 40.0 }, { "Drum loop", &drums, -9.0, 40.0 },
                               { "Mix", &mix, -11.0, 40.0 }, { "Mix", &mix, -9.0, 40.0 },
                               { "Verse and chorus (32 s)", &sections, -14.0, 192.0 }, { "Verse and chorus (32 s)", &sections, -11.0, 192.0 },
                               { "Intro, breakdown, outro (72 s)", &arranged, -14.0, 432.0 },
                               { "Intro, breakdown, outro (72 s)", &arranged, -11.0, 432.0 },
                               { "Intro, breakdown, outro (72 s)", &arranged, -9.0, 432.0 },
                               { "Mix (already louder)", &mix, -16.0, 30.0 }, { "Mix (out of reach)", &mix, -6.0, 60.0 } };

        double worst = 0.0;
        for (const auto& c : cases)
        {
            const auto run = keel::test::runAim (*c.song, c.seconds, c.target, s, sampleRate);
            // At a fixed gain the master is steady after one pass: two passes of the song, the second measured, are enough.
            const double songSeconds = static_cast<double> ((*c.song)[0].size()) / sampleRate;
            const double ideal = keel::test::idealGain (*c.song, std::max (16.0, 2.0 * songSeconds), c.target, s, sampleRate);
            const double error = run.laterIntegrated - c.target;
            const double peakDb = 20.0 * std::log10 (run.samplePeak);
            out << "| " << c.name << " | " << fixed (c.target, 0) << " | " << fixed (c.seconds, 0) << " | "
                << (run.settledAfterSeconds > 0.0 ? fixed (run.settledAfterSeconds, 1) : (run.atLimit ? "at the end of Input's range" : "not yet"))
                << " | " << fixed (run.finalGainDb, 2) << " | " << fixed (ideal, 2) << " | " << fixed (run.laterIntegrated, 2) << " | "
                << fixed (error, 2) << " | " << fixed (peakDb, 2) << " |\n";

            check (run.samplePeak <= s.ceiling, std::string ("Aim: sample peak over the ceiling, ") + c.name);
            const bool reachable = ideal > 0.01 && ideal < 23.99;
            if (reachable)
            {
                worst = std::max (worst, std::abs (error));
                check (std::abs (error) <= 0.3, std::string ("Aim: master more than 0.3 LU from the target, ") + c.name);
            }
            else
                check (run.atLimit, std::string ("Aim: out of reach but not reported, ") + c.name);
        }
        out << "\nWorst error where the target is reachable: " << fixed (worst, 2) << " LU. Where it isn't, Input stops at the end "
            << "of its range (0 or 24 dB) and Aim says so.\n\n";

        aimSinglePass (s, sampleRate);
    }

    // One play of a three-minute song, start to finish, with Aim on from Input 0 dB: what a user gets by playing the
    // song through once and then bouncing it at the Input Aim left. Measurement only; nothing here is checked against
    // the 0.3 LU target, since a single pass is not how the table above runs Aim.
    void aimSinglePass (const keel::LimiterChain::Settings& s, double sampleRate)
    {
        keel::test::Buffer song (2);
        {
            const auto seconds = [sampleRate] (double t) { return static_cast<int> (sampleRate * t); };
            auto add = [&song, sampleRate] (const keel::test::Buffer& part, double gain, double fadeIn, double fadeOut)
            {
                const auto n = part[0].size();
                for (std::size_t ch = 0; ch < 2; ++ch)
                    for (std::size_t i = 0; i < n; ++i)
                    {
                        double g = gain;
                        if (fadeIn > 0.0)
                            g *= std::min (1.0, static_cast<double> (i) / (fadeIn * sampleRate));
                        if (fadeOut > 0.0)
                            g *= std::min (1.0, static_cast<double> (n - i) / (fadeOut * sampleRate));
                        song[ch].push_back (static_cast<float> (g * part[ch][i]));
                    }
            };
            add (keel::test::makeSustained (2, seconds (8.0), sampleRate), 0.25, 2.0, 0.0);   // intro
            add (keel::test::makeMix (2, seconds (24.0), sampleRate, 3), 0.3, 0.0, 0.0);       // verse
            add (keel::test::makeDrumLoop (2, seconds (24.0), sampleRate, 4), 0.9, 0.0, 0.0);  // chorus
            add (keel::test::makeMix (2, seconds (24.0), sampleRate, 6), 0.3, 0.0, 0.0);       // second verse
            add (keel::test::makeDrumLoop (2, seconds (24.0), sampleRate, 7), 0.9, 0.0, 0.0);  // second chorus
            add (keel::test::makeSustained (2, seconds (16.0), sampleRate), 0.2, 0.0, 0.0);    // breakdown
            add (keel::test::makeMix (2, seconds (16.0), sampleRate, 8), 0.6, 0.0, 0.0);       // bridge
            add (keel::test::makeMix (2, seconds (32.0), sampleRate, 5), 0.9, 0.0, 0.0);       // last chorus
            add (keel::test::makeSustained (2, seconds (16.0), sampleRate), 0.25, 0.0, 12.0);  // outro
            scale (song, s.ceiling);
        }
        const double songSeconds = static_cast<double> (song[0].size()) / sampleRate;

        out << "### Single pass\n\n"
            << "A " << fixed (songSeconds, 0) << " s song (intro, verse, chorus, verse, chorus, breakdown of held tones, bridge, "
            << "last chorus, fading outro) played once, start to finish, from Input 0 dB with Aim on. *During the pass* is the "
            << "master's integrated loudness over that one play, Aim's approach included; *bounce* is a second play at the Input "
            << "Aim left, as an offline bounce after the pass would read. Ideal Input by bisection over a whole play. "
            << "Measurement only: not checked against the 0.3 LU target above.\n\n"
            << "| Target (LUFS) | Input found (dB) | Ideal Input (dB) | During the pass (LUFS) | Bounce (LUFS) | Bounce error (LU) | Max sample peak (dB) |\n"
            << "|---|---|---|---|---|---|---|\n";

        for (const double target : { -14.0, -11.0, -9.0 })
        {
            const auto run = keel::test::runAim (song, songSeconds, target, s, sampleRate);
            const double ideal = keel::test::idealGain (song, 2.0 * songSeconds, target, s, sampleRate);
            const double bounce = keel::test::fixedGainLoudness (song, 2.0 * songSeconds, run.finalGainDb, s, sampleRate);
            out << "| " << fixed (target, 0) << " | " << fixed (run.finalGainDb, 2) << " | " << fixed (ideal, 2) << " | "
                << fixed (run.wholeIntegrated, 2) << " | " << fixed (bounce, 2) << " | " << fixed (bounce - target, 2) << " | "
                << fixed (20.0 * std::log10 (run.samplePeak), 2) << " |\n";
            check (run.samplePeak <= s.ceiling, "Aim, single pass: sample peak over the ceiling");
        }
        out << "\n";
    }
}

int main (int argc, char** argv)
{
    std::vector<std::string> args;
    std::string audioDir;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a (argv[i]);
        if (a.rfind ("--audio=", 0) == 0)
            audioDir = a.substr (8);
        else
            args.push_back (a);
    }
    const std::string path = args.size() > 0 ? args[0] : "";
    const bool quick = args.size() > 1 && args[1] == "quick";

    if (! audioDir.empty())
    {
        renderListeningPairs (audioDir);
        return failed ? 1 : 0;
    }

    char date[32];
    const std::time_t now = std::time (nullptr);
    std::strftime (date, sizeof (date), "%Y-%m-%d", std::gmtime (&now));

    out << "# Keel measurements\n\n"
        << "Generated by `tools/measure` on " << date << " from the engine itself; CI regenerates this on every build "
        << "and fails if a guarantee does not hold. Every figure here is measured, not claimed.\n\n";

    ceilingSection (quick ? 2.0 : 20.0);
    latencySection();
    lowEndSection();
    distortionSection();
    intermodulationSection();
    transientSection();
    distortionReadoutSection();
    finePeaksSection();
    tightSection();
    dcFilterSection();
    lookaheadSection();
    keySection();
    steadyLinkSection();
    aimSection();
    clipperSection();
    meterSection();
    deliverySection();
    ditherSection();
    cpuSection (quick ? 2.0 : 10.0);

    out << "Result: " << (failed ? "**some checks failed**" : "all checks passed") << ".\n";

    std::cout << out.str();
    if (! path.empty())
    {
        std::ofstream file (path);
        file << out.str();
    }
    return failed ? 1 : 0;
}
