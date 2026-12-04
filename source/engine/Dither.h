#pragma once

#include <array>
#include <cstdint>

namespace keel
{

/** Word-length reduction with TPDF dither and optional noise shaping (our own
    implementation, from textbook theory: Lipshitz, Wannamaker and Vanderkooy,
    "Quantization and dither: a theoretical survey", JAES 1992).

    - TPDF: the sum of two independent uniform values of one LSB each (2 LSB peak
      to peak), which makes the error's first two moments independent of the
      signal, so it's a steady hiss and never distortion.
    - Shaping (optional) feeds the error back through a filter H(z) with
      h0 = 1, so the noise spectrum takes H's shape:
      - Gentle: H = 1 - z^-1, a first-order tilt away from the low and middle
        frequencies towards the top end (how Keel always shaped).
      - Hearing: H is the minimum-phase filter that puts the noise where the
        threshold of hearing is highest. Minimising the noise power weighted by
        hearing's sensitivity W over FIR H with h0 = 1 is linear prediction:
        H is the prediction-error filter of a process whose spectrum is W, so
        prepare() takes W's autocorrelation and runs Levinson-Durbin. W is
        10^(-ATH/10) with the threshold-in-quiet approximation
        ATH(f) = 3.64 k^-0.8 - 6.5 exp(-0.6 (k - 3.3)^2) + 0.001 k^4 dB, k in kHz
        (Painter and Spanias, "Perceptual coding of digital audio", 1997/2000),
        held within hearingRangeDb of its minimum so the noise pushed above
        16 kHz stays bounded. Designed per sample rate.
    - Output samples land exactly on the target word length's grid and never
      exceed the ceiling: a value past it is set to the largest grid level at or
      under it.

    The output moves at most deviationFor (shape) from the input (3 LSB flat or
    gentle, 12 LSB hearing), so a limiter aiming that far below the ceiling
    (with a margin; see LimiterChain) still keeps it. Off (bits 0) passes audio through untouched. Real-time safe: no
    allocation; a fixed-seed xorshift generator per channel, so renders repeat.
*/
class Dither
{
public:
    static constexpr int maxChannels = 16;
    static constexpr double deviationLsb = 3.0; // flat and gentle

    enum class Shape
    {
        flat,
        gentle,
        hearing
    };

    static constexpr int hearingOrder = 9;
    static constexpr double hearingRangeDb = 30.0;
    /** The hearing shape's feedback is held within this, so its output moves at most hearingDeviationLsb. */
    static constexpr double hearingFeedbackLimitLsb = 10.5;
    static constexpr double hearingDeviationLsb = hearingFeedbackLimitLsb + 1.5;

    /** Largest distance, in LSBs, between an input sample and its dithered output. */
    static constexpr double deviationFor (Shape s) noexcept { return s == Shape::hearing ? hearingDeviationLsb : deviationLsb; }

    Dither() { prepare (44100.0); }

    /** Designs the hearing shape for this rate. Not real-time safe in spirit (a few
        thousand cosines), though it doesn't allocate. */
    void prepare (double sampleRate) noexcept;
    void reset() noexcept;

    /** 0 (off), or 8..24 bits. */
    void setBits (int bits) noexcept;
    /** On: the gentle shape; off: flat. */
    void setShaping (bool shouldShape) noexcept { setShape (shouldShape ? Shape::gentle : Shape::flat); }
    void setShape (Shape newShape) noexcept;
    Shape getShape() const noexcept { return shape; }
    int getBits() const noexcept { return wordBits; }

    /** The hearing shape's error filter (h1..h9; h0 is 1) for the prepared rate. */
    const std::array<double, hearingOrder>& getHearingFilter() const noexcept { return hearingTaps; }

    /** Designs the hearing shape's error filter (h1..h_order) for a sample rate. */
    static std::array<double, hearingOrder> designHearingFilter (double sampleRate) noexcept;

    /** Threshold in quiet in dB (approximation above), frequency in Hz. */
    static double thresholdInQuietDb (double frequency) noexcept;

    /** One LSB for a word length (full scale is 1.0). */
    static double lsbFor (int bits) noexcept;

    void process (float* const* channels, int numChannels, int numSamples, double ceiling) noexcept;

private:
    double nextUniform (int channel) noexcept;
    void processHearing (float* const* channels, int numChannels, int numSamples, double top) noexcept;

    int wordBits = 0;
    double lsb = 0.0;
    Shape shape = Shape::flat;
    std::array<std::uint32_t, maxChannels> state {};
    std::array<double, maxChannels> error {};
    std::array<double, hearingOrder> hearingTaps {};
    std::array<std::array<double, hearingOrder>, maxChannels> history {}; // per channel ring, newest at historyPos
    std::array<int, maxChannels> historyPos {};
};

} // namespace keel
