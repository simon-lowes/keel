#include "Macros.h"

#include <algorithm>
#include <cmath>

namespace keel::macros
{

namespace
{
    /** Moves a 0..1 value towards 1 (amount > 0) or 0 (amount < 0) by |amount| of the way. */
    double towards (double value, double amount) noexcept
    {
        amount = std::clamp (amount, -1.0, 1.0);
        value = std::clamp (value, 0.0, 1.0);
        return amount >= 0.0 ? value + (1.0 - value) * amount : value * (1.0 + amount);
    }

    double scaled (double value, double octaves, double lo, double hi) noexcept
    {
        return std::clamp (value * std::exp2 (octaves), lo, hi);
    }
}

LimiterChain::Settings apply (const LimiterChain::Settings& base, const MacroValues& values) noexcept
{
    auto s = base;

    if (const double d = std::clamp (values.punchDensity, -1.0, 1.0); d != 0.0)
    {
        s.attackSeconds = scaled (s.attackSeconds, d, minAttackSeconds, maxAttackSeconds);
        s.releaseSeconds = scaled (s.releaseSeconds, -1.5 * d, minReleaseSeconds, maxReleaseSeconds);
        s.ride = towards (s.ride, 0.6 * d);
        if (d > 0.0)
            s.releaseAdaptivity = towards (s.releaseAdaptivity, 0.5 * d);
    }

    if (const double l = std::clamp (values.lowEndStability, -1.0, 1.0); l != 0.0)
    {
        s.lowEndHold = towards (s.lowEndHold, l);
        s.lowBandLink = towards (s.lowBandLink, l);
        s.lowWeight = std::clamp (s.lowWeight * std::pow (10.0, -6.0 * l / 20.0), 0.0, maxWeight);
    }

    if (const double e = std::clamp (values.edge, -1.0, 1.0); e != 0.0)
    {
        s.clipBalance = towards (s.clipBalance, e > 0.0 ? 0.6 * e : e);
        s.clipKnee = towards (s.clipKnee, -e);
    }

    return s;
}

} // namespace keel::macros
