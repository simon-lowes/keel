#pragma once

// Sound-quality measurements for the scorecard (docs/SCORECARD.md): intermodulation,
// transient preservation and a drum-like test signal. Shared by the tests and
// tools/measure. Methods are our own, from textbook definitions; no vendor's.

#include "LoudnessMeter.h"
#include "Measurements.h"
#include "TestSignals.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>
#include <random>
#include <vector>

namespace keel::test
{
    inline constexpr int imdFftSize = 65536;

    /** The frequency nearest `frequency` that falls exactly on a bin of an
        imdFftSize-point DFT, so a rectangular window has no leakage. */
    inline double onBin (double frequency, double sampleRate)
    {
        return std::round (frequency * imdFftSize / sampleRate) * sampleRate / imdFftSize;
    }

    /** Power spectrum (bins 0..N/2) of the last imdFftSize samples of `signal`. */
    inline std::vector<double> powerSpectrum (const std::vector<float>& signal)
    {
        std::vector<std::complex<double>> a (imdFftSize);
        const std::size_t start = signal.size() - imdFftSize;
        for (std::size_t n = 0; n < imdFftSize; ++n)
            a[n] = signal[start + n];
        fft (a);
        std::vector<double> power (imdFftSize / 2 + 1);
        for (std::size_t b = 0; b < power.size(); ++b)
            power[b] = std::norm (a[b]);
        return power;
    }

    inline std::size_t binOf (double frequency, double sampleRate)
    {
        return static_cast<std::size_t> (std::llround (std::abs (frequency) * imdFftSize / sampleRate));
    }


    /** A-weighting in dB at a frequency in Hz (IEC 61672-1:2013, formula E.6, with
        its +2.00 dB normalisation to 0 dB at 1 kHz). */
    inline double aWeightingDb (double f)
    {
        const double f1 = 20.598997057618316, f2 = 107.65264864304629, f3 = 737.8622307362901, f4 = 12194.217147998012;
        const double f2sq = f * f;
        const double r = (f4 * f4 * f2sq * f2sq)
                       / ((f2sq + f1 * f1) * std::sqrt (f2sq + f2 * f2) * std::sqrt (f2sq + f3 * f3) * (f2sq + f4 * f4));
        return 20.0 * std::log10 (std::max (r, 1.0e-30)) + 2.0;
    }

    /** ITU-R BS.468 noise weighting in dB, interpolated on a log-frequency axis
        between the amplitude-response table points (0 dB at 1 kHz, +12.2 dB at
        6.3 kHz), from 31.5 Hz to 31.5 kHz; held at the end values beyond. */
    inline double itu468WeightingDb (double f)
    {
        static constexpr double table[][2] = {
            { 31.5, -29.9 }, { 63.0, -23.9 }, { 100.0, -19.8 }, { 200.0, -13.8 }, { 400.0, -7.8 }, { 800.0, -1.9 },
            { 1000.0, 0.0 }, { 2000.0, 5.6 }, { 3150.0, 9.0 }, { 4000.0, 10.5 }, { 5000.0, 11.7 }, { 6300.0, 12.2 },
            { 7100.0, 12.0 }, { 8000.0, 11.4 }, { 9000.0, 10.1 }, { 10000.0, 8.1 }, { 12500.0, 0.0 }, { 14000.0, -5.3 },
            { 16000.0, -11.7 }, { 20000.0, -22.2 }, { 31500.0, -42.7 }
        };
        constexpr std::size_t size = sizeof (table) / sizeof (table[0]);
        if (f <= table[0][0])
            return table[0][1];
        for (std::size_t i = 1; i < size; ++i)
            if (f <= table[i][0])
            {
                const double t = std::log (f / table[i - 1][0]) / std::log (table[i][0] / table[i - 1][0]);
                return table[i - 1][1] + t * (table[i][1] - table[i - 1][1]);
            }
        return table[size - 1][1];
    }

    struct NoiseLevels
    {
        double unweighted = 0.0, aWeighted = 0.0, itu468 = 0.0; // RMS, dB relative to full scale
    };

    /** RMS noise of a signal unweighted, A-weighted and ITU-R 468-weighted (power
        spectrum averaged over whole imdFftSize blocks; DC excluded). */
    inline NoiseLevels noiseLevels (const std::vector<float>& signal, double sampleRate)
    {
        const std::size_t blocks = signal.size() / imdFftSize;
        double plain = 0.0, a = 0.0, itu = 0.0;
        std::vector<std::complex<double>> x (imdFftSize);
        for (std::size_t block = 0; block < blocks; ++block)
        {
            for (std::size_t n = 0; n < imdFftSize; ++n)
                x[n] = signal[block * imdFftSize + n];
            fft (x);
            for (std::size_t b = 1; b <= imdFftSize / 2; ++b)
            {
                const double f = static_cast<double> (b) * sampleRate / imdFftSize;
                const double p = std::norm (x[b]) * (b == imdFftSize / 2 ? 1.0 : 2.0);
                plain += p;
                a += p * std::pow (10.0, aWeightingDb (f) / 10.0);
                itu += p * std::pow (10.0, itu468WeightingDb (f) / 10.0);
            }
        }
        // Parseval: sum |X|^2 over all bins = N * sum x^2.
        const double norm = static_cast<double> (imdFftSize) * static_cast<double> (imdFftSize) * static_cast<double> (std::max<std::size_t> (blocks, 1));
        return { 10.0 * std::log10 (plain / norm), 10.0 * std::log10 (a / norm), 10.0 * std::log10 (itu / norm) };
    }

    /** Two tones: lowAmplitude at `low` plus highAmplitude at `high`, both on bins. */
    inline Buffer makeTwoTone (int channels, int samples, double sampleRate, double low, double lowAmplitude, double high, double highAmplitude)
    {
        auto buffer = makeBuffer (channels, samples);
        const double f1 = onBin (low, sampleRate), f2 = onBin (high, sampleRate);
        for (auto& channel : buffer)
            for (int n = 0; n < samples; ++n)
                channel[static_cast<std::size_t> (n)] = static_cast<float> (lowAmplitude * std::sin (2.0 * std::numbers::pi * f1 * n / sampleRate)
                                                                            + highAmplitude * std::sin (2.0 * std::numbers::pi * f2 * n / sampleRate));
        return buffer;
    }

    /** SMPTE-style IMD: the sidebands high ± k·low (k = 1..4) relative to the high
        tone, in dB (power sum). The tones must sit on bins (makeTwoTone). */
    inline double smpteImdDb (const std::vector<float>& signal, double sampleRate, double low, double high)
    {
        const auto power = powerSpectrum (signal);
        const double f1 = onBin (low, sampleRate), f2 = onBin (high, sampleRate);
        double sidebands = 0.0;
        for (int k = 1; k <= 4; ++k)
            for (double f : { f2 - k * f1, f2 + k * f1 })
                sidebands += power[binOf (f, sampleRate)];
        return 10.0 * std::log10 ((sidebands + 1.0e-300) / power[binOf (f2, sampleRate)]);
    }

    /** Twin-tone (CCIF-style) results for equal tones at f1 < f2, relative to one tone, in dB. */
    struct TwinToneResult
    {
        double difference; // second- and third-order products: f2 − f1, 2f1 − f2, 2f2 − f1
        double everything; // all content that isn't one of the two tones (includes aliasing)
    };

    inline TwinToneResult twinToneImd (const std::vector<float>& signal, double sampleRate, double low, double high)
    {
        const auto power = powerSpectrum (signal);
        const double f1 = onBin (low, sampleRate), f2 = onBin (high, sampleRate);
        const auto b1 = binOf (f1, sampleRate), b2 = binOf (f2, sampleRate);
        const double tone = 0.5 * (power[b1] + power[b2]);

        double products = 0.0;
        for (double f : { f2 - f1, 2.0 * f1 - f2, 2.0 * f2 - f1 })
            if (f < sampleRate * 0.5)
                products += power[binOf (f, sampleRate)];

        double other = 0.0;
        for (std::size_t b = 1; b < power.size(); ++b) // skip DC: it's an offset, not distortion
            if (b != b1 && b != b2)
                other += power[b];

        return { 10.0 * std::log10 ((products + 1.0e-300) / tone), 10.0 * std::log10 ((other + 1.0e-300) / tone) };
    }

    /** A drum-like loop at 120 bpm (kick on every beat, snare on 2 and 4, hats on
        eighths) over a sustained bass note, normalised to a sample peak of 1. Its
        sharp onsets and sustained low end are what transient preservation is
        about. Deterministic for a given seed. */
    inline Buffer makeDrumLoop (int channels, int samples, double sampleRate, unsigned seed = 1)
    {
        auto buffer = makeBuffer (channels, samples);
        std::mt19937 random (seed);
        std::uniform_real_distribution<double> noise (-1.0, 1.0);
        const int beat = static_cast<int> (sampleRate * 0.5), eighth = beat / 2;

        for (int ch = 0; ch < channels; ++ch)
        {
            auto& x = buffer[static_cast<std::size_t> (ch)];
            double previousNoise = 0.0;
            for (int n = 0; n < samples; ++n)
            {
                const double tBeat = (n % beat) / sampleRate;
                const int beatIndex = n / beat;
                const double tEighth = (n % eighth) / sampleRate;

                // Kick: a falling sine sweep, 120 Hz to 50 Hz, decaying.
                const double kickPhase = 2.0 * std::numbers::pi * (50.0 * tBeat + 70.0 * 0.03 * (1.0 - std::exp (-tBeat / 0.03)));
                double s = 1.0 * std::exp (-tBeat / 0.15) * std::sin (kickPhase);

                // Snare on beats 2 and 4: a 190 Hz body plus noise.
                const double white = noise (random);
                if (beatIndex % 2 == 1)
                    s += std::exp (-tBeat / 0.08) * (0.35 * std::sin (2.0 * std::numbers::pi * 190.0 * tBeat) + 0.6 * white);

                // Hats: very short, high-passed (first difference) noise.
                s += 0.25 * std::exp (-tEighth / 0.015) * (white - previousNoise) * 0.5;
                previousNoise = white;

                // Sustained bass.
                s += 0.25 * std::sin (2.0 * std::numbers::pi * 55.0 * n / sampleRate + ch * 0.3);

                x[static_cast<std::size_t> (n)] = static_cast<float> (s);
            }
        }

        const float peak = samplePeak (buffer);
        for (auto& channel : buffer)
            for (auto& v : channel)
                v /= peak;
        return buffer;
    }

    /** The drum loop under tonal parts, normalised to a sample peak of 1: a four-chord
        pad (A minor, F, C, G; one chord per bar, 8 band-limited harmonics per note,
        voiced a little differently left and right) and a plucked bass following the
        roots. Sustained harmonics are where a limiter's gain movement turns into
        intermodulation; the drums are what move it. Deterministic for a given seed. */
    inline Buffer makeMix (int channels, int samples, double sampleRate, unsigned seed = 1)
    {
        auto buffer = makeDrumLoop (channels, samples, sampleRate, seed);
        const int bar = static_cast<int> (sampleRate * 2.0), beat = bar / 4;
        // MIDI notes: A minor, F major, C major, G major (third inversions kept close).
        constexpr int chords[4][3] = { { 57, 60, 64 }, { 53, 57, 60 }, { 55, 60, 64 }, { 55, 59, 62 } };
        constexpr int roots[4] = { 33, 29, 36, 31 };
        auto hz = [] (int note) { return 440.0 * std::pow (2.0, (note - 69) / 12.0); };
        const double nyquist = 0.5 * sampleRate;

        for (int ch = 0; ch < channels; ++ch)
        {
            auto& x = buffer[static_cast<std::size_t> (ch)];
            const double detune = ch == 0 ? 0.998 : 1.002;
            for (int n = 0; n < samples; ++n)
            {
                const int chord = (n / bar) % 4;
                const double tBar = (n % bar) / sampleRate, tBeat = (n % beat) / sampleRate;
                const double t = n / sampleRate;

                double pad = 0.0;
                for (int note : chords[chord])
                {
                    const double f0 = hz (note) * detune;
                    for (int h = 1; h <= 8 && h * f0 < nyquist; ++h)
                        pad += std::sin (2.0 * std::numbers::pi * h * f0 * t + h * note) / h;
                }
                const double swell = std::min (1.0, tBar / 0.05) * std::min (1.0, (2.0 - tBar) / 0.05);
                double s = 0.25 * swell * pad;

                const double fb = hz (roots[chord]);
                double bass = 0.0;
                for (int h = 1; h <= 6 && h * fb < nyquist; ++h)
                    bass += std::sin (2.0 * std::numbers::pi * h * fb * tBeat) / (h * h);
                s += 0.5 * std::exp (-tBeat / 0.25) * std::min (1.0, tBeat / 0.002) * bass;

                x[static_cast<std::size_t> (n)] = static_cast<float> (x[static_cast<std::size_t> (n)] + s);
            }
        }

        const float peak = samplePeak (buffer);
        for (auto& channel : buffer)
            for (auto& v : channel)
                v /= peak;
        return buffer;
    }

    /** Exposed sustained tones and no drums: a struck, slightly inharmonic
        piano-like chord every 2 s (A minor, F, C, G; partials decaying faster the
        higher they are) under a voice-like held note with vibrato (harmonics shaped
        by two vowel-like formants). Where a limiter or clipper shapes a held tone,
        nothing in this signal hides it. Peak normalised to 1. */
    inline Buffer makeSustained (int channels, int samples, double sampleRate)
    {
        Buffer buffer (static_cast<std::size_t> (channels), std::vector<float> (static_cast<std::size_t> (samples), 0.0f));
        const int bar = static_cast<int> (sampleRate * 2.0);
        constexpr int chords[4][3] = { { 57, 60, 64 }, { 53, 57, 60 }, { 55, 60, 64 }, { 55, 59, 62 } };
        constexpr int roots[4] = { 45, 41, 48, 43 };
        constexpr int melody[4] = { 76, 77, 76, 74 };
        auto hz = [] (int note) { return 440.0 * std::pow (2.0, (note - 69) / 12.0); };
        const double nyquist = 0.5 * sampleRate, twoPi = 2.0 * std::numbers::pi;
        auto formant = [] (double f, double centre, double width) { return std::exp (-0.5 * std::pow ((f - centre) / width, 2.0)); };

        for (int ch = 0; ch < channels; ++ch)
        {
            auto& x = buffer[static_cast<std::size_t> (ch)];
            const double detune = ch == 0 ? 0.999 : 1.001;
            double voicePhase = 0.0;
            for (int n = 0; n < samples; ++n)
            {
                const int chord = (n / bar) % 4;
                const double tBar = (n % bar) / sampleRate, t = n / sampleRate;

                // Piano-like: each note struck at the bar, partials h f0 sqrt(1 + B h^2).
                double piano = 0.0;
                const double strike = std::min (1.0, tBar / 0.003);
                auto note = [&] (int midi, double level)
                {
                    const double f0 = hz (midi) * detune;
                    for (int h = 1; h <= 12; ++h)
                    {
                        const double f = h * f0 * std::sqrt (1.0 + 0.0004 * h * h);
                        if (f >= nyquist)
                            break;
                        piano += level * std::exp (-tBar / (1.6 / std::sqrt (static_cast<double> (h))))
                               * std::sin (twoPi * f * tBar + h * midi) / std::pow (h, 1.2);
                    }
                };
                for (int m : chords[chord])
                    note (m, 1.0);
                note (roots[chord], 1.3);

                // Voice-like: one held note per bar, 80 ms swell, 5.5 Hz vibrato of ±0.5 %.
                const double f0 = hz (melody[chord]) * (1.0 + 0.005 * std::sin (twoPi * 5.5 * t));
                voicePhase += twoPi * f0 / sampleRate;
                double voice = 0.0;
                for (int h = 1; h <= 20 && h * f0 < nyquist; ++h)
                    voice += (formant (h * f0, 700.0, 250.0) + 0.6 * formant (h * f0, 1200.0, 300.0) + 0.05) / h * std::sin (h * voicePhase);
                const double swell = std::min (1.0, tBar / 0.08) * std::min (1.0, (2.0 - tBar) / 0.08);

                x[static_cast<std::size_t> (n)] = static_cast<float> (strike * 0.3 * piano + 0.6 * swell * voice);
            }
        }

        const float peak = samplePeak (buffer);
        for (auto& channel : buffer)
            for (auto& v : channel)
                v /= peak;
        return buffer;
    }

    /** A stereo mix whose channels need different amounts of limiting, for stereo
        linking: the sustained piano and voice (makeSustained) identical in both
        channels, so centred; the drum loop hard left; and a bright held synth
        (A3 and E4, 10 harmonics each) hard right, 4 s on and 4 s off with 50 ms
        fades, so the right channel spends long stretches louder than the left.
        Two channels; peak normalised to 1. */
    inline Buffer makeWideMix (int samples, double sampleRate)
    {
        const auto pad = makeSustained (1, samples, sampleRate);
        const auto drums = makeDrumLoop (1, samples, sampleRate, 7);
        auto buffer = makeBuffer (2, samples);
        const double nyquist = 0.5 * sampleRate, twoPi = 2.0 * std::numbers::pi;
        for (int n = 0; n < samples; ++n)
        {
            const auto i = static_cast<std::size_t> (n);
            const double t = n / sampleRate, tCycle = std::fmod (t, 8.0);
            const double gate = tCycle < 4.0 ? std::min (1.0, tCycle / 0.05) * std::min (1.0, (4.0 - tCycle) / 0.05) : 0.0;
            double synth = 0.0;
            for (double f0 : { 220.0, 329.63 })
                for (int h = 1; h <= 10 && h * f0 < nyquist; ++h)
                    synth += std::sin (twoPi * h * f0 * t + 0.7 * h) / h;
            buffer[0][i] = static_cast<float> (0.45 * pad[0][i] + 0.9 * drums[0][i]);
            buffer[1][i] = static_cast<float> (0.45 * pad[0][i] + 0.3 * gate * synth);
        }

        const float peak = samplePeak (buffer);
        for (auto& channel : buffer)
            for (auto& v : channel)
                v /= peak;
        return buffer;
    }

    /** Peak over RMS of all channels, in dB, from sample `from` on. */
    inline double crestFactorDb (const Buffer& buffer, std::size_t from = 0)
    {
        double peak = 0.0, sum = 0.0, count = 0.0;
        for (const auto& channel : buffer)
            for (std::size_t n = from; n < channel.size(); ++n)
            {
                peak = std::max (peak, static_cast<double> (std::abs (channel[n])));
                sum += static_cast<double> (channel[n]) * channel[n];
                count += 1.0;
            }
        return 20.0 * std::log10 (peak / std::sqrt (sum / count));
    }

    /** How much the output's short-term level contour (1 ms RMS windows, in dB)
        departs from the input's, once the overall gain change is removed: the RMS
        of the difference, in dB. A pure gain scores 0; limiting that flattens
        onsets scores higher. Only windows within 40 dB of the input's loudest
        count, so silence doesn't dominate. `output` must be aligned with `input`
        (latency removed); both are compared from sample `from` on. */
    inline double envelopeErrorDb (const Buffer& input, const Buffer& output, double sampleRate, std::size_t from = 0)
    {
        const auto window = static_cast<std::size_t> (sampleRate * 0.001);
        std::vector<double> inEnv, outEnv;
        for (std::size_t start = from; start + window <= input[0].size() && start + window <= output[0].size(); start += window)
        {
            double a = 0.0, b = 0.0;
            for (std::size_t ch = 0; ch < input.size(); ++ch)
                for (std::size_t n = start; n < start + window; ++n)
                {
                    a += static_cast<double> (input[ch][n]) * input[ch][n];
                    b += static_cast<double> (output[ch][n]) * output[ch][n];
                }
            inEnv.push_back (10.0 * std::log10 (a / window + 1.0e-30));
            outEnv.push_back (10.0 * std::log10 (b / window + 1.0e-30));
        }

        const double loudest = *std::max_element (inEnv.begin(), inEnv.end());
        double mean = 0.0, count = 0.0;
        for (std::size_t i = 0; i < inEnv.size(); ++i)
            if (inEnv[i] > loudest - 40.0)
            {
                mean += outEnv[i] - inEnv[i];
                count += 1.0;
            }
        mean /= count;

        double sum = 0.0;
        for (std::size_t i = 0; i < inEnv.size(); ++i)
            if (inEnv[i] > loudest - 40.0)
            {
                const double d = outEnv[i] - inEnv[i] - mean;
                sum += d * d;
            }
        return std::sqrt (sum / count);
    }

    /** Integrated loudness (BS.1770) of a buffer, in LUFS. */
    inline double integratedLufs (const Buffer& buffer, double sampleRate)
    {
        LoudnessMeter meter;
        meter.prepare (sampleRate, static_cast<int> (buffer.size()));
        std::vector<const float*> p (buffer.size());
        for (std::size_t ch = 0; ch < buffer.size(); ++ch)
            p[ch] = buffer[ch].data();
        meter.process (p.data(), static_cast<int> (buffer.size()), static_cast<int> (buffer[0].size()));
        return meter.getIntegrated();
    }
} // namespace keel::test
