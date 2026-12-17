#pragma once

// Measurements shared by the tests and the published report (tools/measure).

#include "Clipper.h"
#include "Oversampler.h"
#include "TestSignals.h"

#include <cmath>
#include <complex>
#include <numbers>
#include <vector>

namespace keel::test
{
    inline Buffer makeSine (int channels, int samples, double sampleRate, double frequency, double amplitude)
    {
        auto buffer = makeBuffer (channels, samples);
        for (auto& channel : buffer)
            for (int n = 0; n < samples; ++n)
                channel[static_cast<std::size_t> (n)] = static_cast<float> (amplitude * std::sin (2.0 * std::numbers::pi * frequency * n / sampleRate));
        return buffer;
    }

    /** THD+N in dB: everything that isn't the fundamental (a least-squares fit of
        sine, cosine and DC at the known frequency), relative to the fundamental. */
    inline double thdPlusNoiseDb (const std::vector<float>& signal, std::size_t from, double sampleRate, double frequency)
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

    inline void fft (std::vector<std::complex<double>>& a)
    {
        const std::size_t n = a.size();
        for (std::size_t i = 1, j = 0; i < n; ++i)
        {
            std::size_t bit = n >> 1;
            for (; (j & bit) != 0; bit >>= 1)
                j ^= bit;
            j ^= bit;
            if (i < j)
                std::swap (a[i], a[j]);
        }
        for (std::size_t len = 2; len <= n; len <<= 1)
        {
            const double angle = -2.0 * std::numbers::pi / static_cast<double> (len);
            const std::complex<double> step (std::cos (angle), std::sin (angle));
            for (std::size_t i = 0; i < n; i += len)
            {
                std::complex<double> w (1.0, 0.0);
                for (std::size_t j = 0; j < len / 2; ++j)
                {
                    const auto u = a[i + j], v = a[i + j + len / 2] * w;
                    a[i + j] = u + v;
                    a[i + j + len / 2] = u - v;
                    w *= step;
                }
            }
        }
    }

    inline constexpr int fftSize = 8192;

    /** Clips a sine on bin `bin` of an fftSize-point DFT at the base rate, running
        the clipper at `factor` times the rate between the oversampler's filters.
        Returns everything that isn't the fundamental or one of its in-band
        harmonics (that is, aliasing) relative to the fundamental, in dB.
        exactClip mirrors LimiterChain::Settings::exactClip. */
    inline double aliasingDb (int order, int factor, double knee, int bin, double amplitude, bool exactClip = false)
    {
        constexpr int block = 512;
        keel::Oversampler oversampler;
        oversampler.prepare (1, block, 32);
        oversampler.setFactor (factor);

        keel::Clipper clipper;
        clipper.prepare (1);
        clipper.setThreshold (1.0);
        clipper.setKnee (knee);
        clipper.setOrder (order);
        clipper.setExactPieces (factor >= 32 || exactClip); // as LimiterChain does

        const int total = 4 * fftSize; // the last fftSize samples are steady state
        std::vector<float> signal (static_cast<std::size_t> (total));
        for (int n = 0; n < total; ++n)
            signal[static_cast<std::size_t> (n)] = static_cast<float> (amplitude * std::sin (2.0 * std::numbers::pi * bin * (n % fftSize) / fftSize));

        for (int start = 0; start < total; start += block)
        {
            float* p[] = { signal.data() + start };
            if (factor > 1)
            {
                auto* const* up = oversampler.upsample (p, 1, block);
                clipper.process (up, 1, block * factor);
                oversampler.downsample (p, 1, block);
            }
            else
            {
                clipper.process (p, 1, block);
            }
        }

        std::vector<std::complex<double>> spectrum (fftSize);
        for (int n = 0; n < fftSize; ++n)
            spectrum[static_cast<std::size_t> (n)] = signal[static_cast<std::size_t> (total - fftSize + n)];
        fft (spectrum);

        std::vector<bool> wanted (fftSize / 2 + 1, false);
        for (long m = 1; m * bin <= fftSize / 2; m += 2)
            wanted[static_cast<std::size_t> (m * bin)] = true;

        double fundamental = 0.0, other = 0.0;
        for (int b = 1; b <= fftSize / 2; ++b)
        {
            const double power = std::norm (spectrum[static_cast<std::size_t> (b)]);
            if (b == bin)
                fundamental = power;
            else if (! wanted[static_cast<std::size_t> (b)])
                other += power;
        }
        return 10.0 * std::log10 ((other + 1.0e-300) / fundamental);
    }

    // 929 is prime, so no alias lands on a harmonic: about 5 kHz at 44.1 kHz.
    inline constexpr int testBin = 929;
} // namespace keel::test
