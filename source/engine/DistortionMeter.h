#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace keel
{

/** What the processing does that a volume knob couldn't: a running distortion
    reading of the master against its own input. Our own measure, defined here.

    Each 100 ms hop, per channel, the input (lined up with the output) is fitted
    to the output with the single gain that matches it best (least squares). The
    fitted part is what a fixed gain would give; the residual is everything else:
    gain moving within the hop, clipping, the true-peak stage, dither. The
    reading is the residual's power relative to the fitted part's, in dB, summed
    over channels, so for a steady tone it is that tone's THD+N.

    Both signals first go through the same low-pass, a 12th-order Butterworth at
    bandEdge times the sample rate (16.8 kHz at 48 kHz, 15.4 kHz at 44.1 kHz;
    bilinear, so 130 dB down by the oversampling filters' passband edge at
    0.4535 of the rate). The oversampling filters' work near Nyquist is not distortion,
    and a fixed gain can't explain a filter, so it is left out; what the limiter
    adds in the band, and any of it that folds down, is counted. A pure gain is
    still a pure gain after the same filter.

    The residual is worked out against the previous hop's gain, so it doesn't
    lose precision when the gain is steady: a pure gain reads at the float floor
    of the signals, not at the cancellation error of large sums.

    - Recent: the last four hops (400 ms, as momentary loudness).
    - Overall: every hop since the last reset.

    Hops whose output is quieter than -70 dBFS (mean square) are left out, as
    loudness gating leaves out silence; with nothing measured, the has...Reading()
    calls are false. Zero residual reads as -infinity.

    pause() drops the hop in progress and the given number of samples after it,
    for when the input and output stop lining up (a latency change); the band
    limit restarts from silence after it.

    Real-time safe: prepare() allocates; nothing else does.
*/
class DistortionMeter
{
public:
    static constexpr double hopSeconds = 0.1;
    static constexpr int recentHops = 4;
    static constexpr double gateDb = -70.0;
    static constexpr double bandEdge = 0.35;
    static constexpr int bandSections = 6;

    void prepare (double sampleRate, int numChannels);
    void reset() noexcept;          // everything
    void resetOverall() noexcept;   // the overall reading only

    /** `reference` is the input lined up with `output`; both are read, never written. */
    void process (const float* const* reference, const float* const* output, int numChannels, int numSamples) noexcept;

    void pause (int samples) noexcept;

    bool hasRecentReading() const noexcept { return recentFit > 0.0 || recentResidual > 0.0; }
    bool hasOverallReading() const noexcept { return overallFit > 0.0 || overallResidual > 0.0; }

    /** dB; -infinity when there's no residual or no reading. */
    double getRecentDb() const noexcept { return toDb (recentResidual, recentFit); }
    double getOverallDb() const noexcept { return toDb (overallResidual, overallFit); }

    /** Residual over fitted power for given sums (dB); public for testing. */
    static double toDb (double residual, double fitted) noexcept;

    int getHopLength() const noexcept { return static_cast<int> (hopLength); }

    struct Biquad
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };

    /** The band-limiting sections (a fixed fraction of the rate); public for testing. */
    static std::array<Biquad, bandSections> bandLimit() noexcept;

    /** The band limit's magnitude at a frequency (for tests and the report). */
    double bandMagnitudeAt (double hz) const noexcept;

private:
    struct Sums
    {
        // e = y - g0 x, with g0 the channel's gain from the previous hop.
        double xx = 0.0, ee = 0.0, ex = 0.0, yy = 0.0;
    };

    /** The reference and the output go through the same sections side by side:
        lane 0 the reference, lane 1 the output. Each lane does exactly what a
        scalar filter would, in the same order, so the readout is unchanged. */
    struct Lanes
    {
        double v[2] {};
    };

    struct Channel
    {
        Sums sums;
        double previousGain = 0.0;
        std::array<Lanes, 2 * bandSections> state {};
    };

    template <int count>
    void processChannels (const float* const* reference, const float* const* output, int firstChannel, int offset, int n) noexcept;

    void finishHop() noexcept;

    int channelCount = 1;
    std::size_t hopLength = 4800, samplesInHop = 0;
    std::int64_t pausedSamples = 0;
    double gateMeanSquare = 1.0e-7;

    double rate = 48000.0;
    std::array<Biquad, bandSections> band {};
    std::vector<Channel> channelState;

    std::array<double, recentHops> hopResidual {}, hopFit {};
    std::size_t hopWrite = 0;
    double recentResidual = 0.0, recentFit = 0.0;
    double overallResidual = 0.0, overallFit = 0.0;
};

} // namespace keel
