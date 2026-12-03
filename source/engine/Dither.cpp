#include "Dither.h"

#include <algorithm>
#include <cmath>

namespace keel
{

void Dither::reset() noexcept
{
    for (std::size_t ch = 0; ch < state.size(); ++ch)
        state[ch] = 0x9e3779b9u ^ static_cast<std::uint32_t> (ch * 0x85ebca6bu + 1u);
    error.fill (0.0);
}

void Dither::setBits (int bits) noexcept
{
    const int newBits = bits <= 0 ? 0 : std::clamp (bits, 8, 24);
    if (newBits != wordBits)
    {
        wordBits = newBits;
        lsb = lsbFor (wordBits);
        reset();
    }
}

double Dither::lsbFor (int bits) noexcept
{
    return bits <= 0 ? 0.0 : std::ldexp (1.0, 1 - bits); // full scale +-1 is 2^bits levels
}

double Dither::nextUniform (int channel) noexcept
{
    auto& x = state[static_cast<std::size_t> (channel)];
    if (x == 0)
        x = 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return (static_cast<double> (x) + 0.5) / 4294967296.0 - 0.5; // (-0.5, 0.5)
}

void Dither::process (float* const* channels, int numChannels, int numSamples, double ceiling) noexcept
{
    if (wordBits == 0)
        return;

    // The largest level on the grid at or under the ceiling.
    const double top = std::floor (ceiling / lsb) * lsb;
    const int used = std::min (numChannels, maxChannels);

    for (int ch = 0; ch < used; ++ch)
    {
        float* x = channels[ch];
        double& e = error[static_cast<std::size_t> (ch)];
        for (int i = 0; i < numSamples; ++i)
        {
            const double wanted = static_cast<double> (x[i]) - (shaping ? e : 0.0);
            const double tpdf = (nextUniform (ch) + nextUniform (ch)) * lsb;
            double y = std::round ((wanted + tpdf) / lsb) * lsb;
            y = std::clamp (y, -top, top);
            // Bounded, so a clamp can never wind the feedback up.
            e = std::clamp (y - wanted, -1.5 * lsb, 1.5 * lsb);
            x[i] = static_cast<float> (y);
        }
    }
}

} // namespace keel
