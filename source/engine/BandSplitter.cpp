#include "BandSplitter.h"

#include <algorithm>
#include <cmath>

namespace keel
{

void BandSplitter::Svf::setCutoff (double hz, double rate) noexcept
{
    const double safeRate = (std::isfinite (rate) && rate > 0.0) ? rate : 48000.0;
    const double safeHz = (std::isfinite (hz) && hz > 0.0) ? hz : lowCrossoverHz;
    g = std::tan (3.141592653589793 * std::min (safeHz, 0.45 * safeRate) / safeRate);
}

double BandSplitter::Svf::process (double x, double& high) noexcept
{
    high = (x - (k + g) * s1 - s2) / (1.0 + g * (g + k));
    const double band = g * high + s1;
    s1 = g * high + band;
    const double low = g * band + s2;
    s2 = g * band + low;
    return low;
}

void BandSplitter::prepare (double sampleRate) noexcept
{
    if (! std::isfinite (sampleRate) || sampleRate < 8000.0)
        sampleRate = 48000.0;
    else
        sampleRate = std::min (sampleRate, 768000.0);

    for (auto* f : { &lowA, &lowLp, &lowHp })
        f->setCutoff (lowCrossoverHz, sampleRate);
    for (auto* f : { &highA, &highLp, &highHp })
        f->setCutoff (highCrossoverHz, sampleRate);
    envelopeCoefficient = std::exp (-1.0 / (envelopeSeconds * sampleRate));
    reset();
}

void BandSplitter::reset() noexcept
{
    for (auto* f : { &lowA, &lowLp, &lowHp, &highA, &highLp, &highHp })
        f->reset();
    lowPower = midPower = highPower = 0.0;
}

BandSplitter::Bands BandSplitter::process (double x) noexcept
{
    if (! std::isfinite (x))
        x = 0.0;

    // Lower crossover: the first section gives both outputs, each cascaded once more.
    double hp = 0.0, unused = 0.0;
    const double lp = lowA.process (x, hp);
    Bands bands;
    bands.low = lowLp.process (lp, unused);
    double aboveLow = 0.0;
    lowHp.process (hp, aboveLow);

    // Upper crossover, on what's above the lower one.
    double hp2 = 0.0;
    const double lp2 = highA.process (aboveLow, hp2);
    bands.mid = highLp.process (lp2, unused);
    highHp.process (hp2, bands.high);
    return bands;
}

double BandSplitter::weightFactor (double x, double lowWeight, double midWeight, double highWeight) noexcept
{
    const auto b = process (x);
    const double c = envelopeCoefficient;
    lowPower = c * lowPower + (1.0 - c) * b.low * b.low;
    midPower = c * midPower + (1.0 - c) * b.mid * b.mid;
    highPower = c * highPower + (1.0 - c) * b.high * b.high;

    if (! std::isfinite (lowPower) || ! std::isfinite (midPower) || ! std::isfinite (highPower))
    {
        reset();
        return 1.0;
    }

    if (lowWeight == 1.0 && midWeight == 1.0 && highWeight == 1.0)
        return 1.0;

    const double low = std::sqrt (lowPower), mid = std::sqrt (midPower), high = std::sqrt (highPower);
    const double total = low + mid + high;
    if (total <= 1.0e-30)
        return 1.0;
    return (lowWeight * low + midWeight * mid + highWeight * high) / total;
}

} // namespace keel
