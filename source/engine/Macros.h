#pragma once

#include "LimiterChain.h"

namespace keel
{

/** Keel's perceptual macros: a few big controls that move the detailed settings
    underneath.

    Each macro is bipolar, -1..1, with 0 neutral. At 0 a macro changes nothing at
    all, so sessions saved before the macros existed sound the same. Away from 0
    a macro offsets the detailed settings the user chose, rather than replacing
    them, and the interface shows the resulting value on each detailed control.

    - Punch / Density (-1 punch .. +1 density). Towards density: a longer, gentler
      attack, a faster release, more of the slow ride and more release
      adaptivity, so the level stays up between hits. Towards punch: a shorter
      attack, a slower release and less ride, so hits stand out from what's
      between them.
    - Low-end Stability (-1 .. +1). Up: more low-end hold, a stronger low-band
      stereo link and less bass in the ride's detection, so bass is neither
      waveshaped nor pumping and stays centred. Down: the reverse, for material
      where bass should push the limiter.
    - Edge (-1 .. +1). Up: the clipper takes more of the peak reduction with a
      harder knee, for a brighter, more forward edge. Down: less clipping with a
      softer knee.

    Results are clamped to the ranges the plug-in's controls allow.
*/
struct MacroValues
{
    double punchDensity = 0.0;
    double lowEndStability = 0.0;
    double edge = 0.0;
};

namespace macros
{
    // The plug-in's control ranges (keep in step with PluginProcessor.cpp).
    inline constexpr double minAttackSeconds = 0.00005, maxAttackSeconds = 0.005;
    inline constexpr double minReleaseSeconds = 0.001, maxReleaseSeconds = 1.0;
    inline constexpr double maxWeight = 3.981071705534972; // +12 dB

    /** The detailed settings that result from applying the macros to `base`. */
    LimiterChain::Settings apply (const LimiterChain::Settings& base, const MacroValues& values) noexcept;
}

} // namespace keel
