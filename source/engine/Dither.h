#pragma once

#include <array>
#include <cstdint>

namespace keel
{

/** Word-length reduction with TPDF dither and optional first-order noise shaping
    (our own implementation, from textbook theory: Lipshitz, Wannamaker and
    Vanderkooy, "Quantization and dither: a theoretical survey", JAES 1992).

    - TPDF: the sum of two independent uniform values of one LSB each (2 LSB peak
      to peak), which makes the error's first two moments independent of the
      signal, so it's a steady hiss and never distortion.
    - Shaping (optional): the error is fed back through 1 - z^-1, tilting the
      noise away from the low and middle frequencies (where hearing is most
      sensitive) towards the top end.
    - Output samples land exactly on the target word length's grid and never
      exceed the ceiling: a value past it is set to the largest grid level at or
      under it.

    The output moves at most deviationLsb (3 LSB) from the input, so a limiter
    aiming deviationLsb below the ceiling (with a margin; see LimiterChain) still
    keeps it. Off (bits 0) passes audio through untouched. Real-time safe: no
    allocation; a fixed-seed xorshift generator per channel, so renders repeat.
*/
class Dither
{
public:
    static constexpr int maxChannels = 16;
    static constexpr double deviationLsb = 3.0;

    void reset() noexcept;

    /** 0 (off), or 8..24 bits. */
    void setBits (int bits) noexcept;
    void setShaping (bool shouldShape) noexcept { shaping = shouldShape; }
    int getBits() const noexcept { return wordBits; }

    /** One LSB for a word length (full scale is 1.0). */
    static double lsbFor (int bits) noexcept;

    void process (float* const* channels, int numChannels, int numSamples, double ceiling) noexcept;

private:
    double nextUniform (int channel) noexcept;

    int wordBits = 0;
    double lsb = 0.0;
    bool shaping = false;
    std::array<std::uint32_t, maxChannels> state {};
    std::array<double, maxChannels> error {};
};

} // namespace keel
