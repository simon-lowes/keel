#pragma once

#include <array>
#include <cmath>
#include <limits>

namespace keel
{

/** Delivery specifications a master can be checked against.

    Meter-only: choosing one never changes the audio. Each entry holds a
    loudness window and a true-peak limit, taken from the published document
    (sources in docs/SCORECARD.md):

    - EBU R 128-2023 (v5.0, November 2023): target -23.0 LUFS; ±1.0 LU where
      the target can't be met exactly (recommendation h); true peak shall not
      exceed -1 dBTP (recommendation m).
    - ATSC A/85:2026: target -24 LKFS with about ±2 dB measurement tolerance
      (Annex I.7); true peak kept below -2 dBTP (Annex I.7, Table M.1).
      Long-form content is measured with dialogue gating there; Keel measures
      the whole programme (BS.1770 integrated), which is what A/85 asks for
      short-form content and what music masters are judged by.
    - ATSC A/85:2026 streaming (Annex L, Table M.1): a single target anywhere
      from -27 to -23 LKFS; true peak below -2 dBTP.
    - Spotify: normalises to -14 LUFS (louder masters are turned down, so
      loudness is reported, never failed); recommends below -1 dBTP, or
      -2 dBTP for masters louder than -14 LUFS.
    - ARIB TR-B32 (Japan): target -24 LKFS, ±1 LKFS, true peak not above
      -1 dBTP, as ITU-R Report BS.2434-0 (10/2018, Tables 1 and 2 and
      section 4.2) states them. ARIB's own body text (sections 2.1.4, 2.1.5,
      2.2.4) has not been read: its public sample shows headings only.

    - Custom (delivery::custom): a target, tolerance and true-peak limit the
      user sets, for a client's or platform's own figures. Pro-L 2 lets its
      loudness target be typed in but has no tolerance or peak limit there.

    Comparisons use values rounded to 0.1 dB, as the meters display them: a
    master limited to -1 dBTP reads -1.0 and complies with a -1 dBTP limit.
*/
struct DeliverySpec
{
    const char* name;
    double lowestLufs, highestLufs;   // loudness window; -inf/+inf when loudness isn't checked
    double truePeakLimitDb;           // highest permitted true peak
    double louderLimitDb;             // the limit for masters louder than louderAboveLufs (Spotify), else truePeakLimitDb
    double louderAboveLufs;
    double referenceLufs;             // the loudness quoted in the readout (target, or window centre)
    bool checksLoudness;
};

namespace delivery
{
    inline constexpr double inf = std::numeric_limits<double>::infinity();

    /** In the order of the plug-in's "Delivery Check" choice, after "Off". */
    inline constexpr std::array<DeliverySpec, 5> specs { {
        { "EBU R 128", -24.0, -22.0, -1.0, -1.0, inf, -23.0, true },
        { "ATSC A/85", -26.0, -22.0, -2.0, -2.0, inf, -24.0, true },
        { "A/85 streaming", -27.0, -23.0, -2.0, -2.0, inf, -25.0, true },
        { "Spotify", -inf, inf, -1.0, -2.0, -14.0, -14.0, false },
        { "ARIB TR-B32", -25.0, -23.0, -1.0, -1.0, inf, -24.0, true }, // appended: saved choices keep their index
    } };

    /** The Custom choice's limits, as the plug-in's three Custom controls set them. */
    inline constexpr double customLowestTarget = -36.0, customHighestTarget = -6.0;
    inline constexpr double customHighestTolerance = 5.0;
    inline constexpr double customLowestPeak = -9.0, customHighestPeak = 0.0;

    enum class Loudness
    {
        noReading, // nothing measured yet (integrated loudness is -inf)
        tooQuiet,
        within,
        tooLoud,
        notChecked // the spec reports loudness only
    };

    struct Verdict
    {
        Loudness loudness = Loudness::noReading;
        bool truePeakOk = true;
        double offsetLu = 0.0;      // integrated minus the spec's reference (0 with no reading)
        double truePeakLimitDb = 0.0;
        double truePeakMarginDb = 0.0; // limit minus measured true peak; negative when over

        bool complies() const noexcept
        {
            return truePeakOk && (loudness == Loudness::within || loudness == Loudness::notChecked);
        }
    };

    /** Rounds to 0.1 dB, as displayed; keeps infinities. */
    inline double displayed (double db) noexcept
    {
        return std::isfinite (db) ? std::round (db * 10.0) / 10.0 : db;
    }

    /** A spec the user sets: a target loudness with a symmetric tolerance, and a
        true-peak limit. Out-of-range inputs are clamped to the controls' ranges.
        Every figure is rounded to 0.1 dB, as the controls and meters display
        them, so a float parameter's -14.3 means -14.3 exactly and tolerance 0
        accepts the target as displayed. */
    inline DeliverySpec custom (double targetLufs, double toleranceLu, double truePeakLimitDb) noexcept
    {
        const double target = targetLufs < customLowestTarget ? customLowestTarget
                            : (targetLufs > customHighestTarget ? customHighestTarget : targetLufs);
        const double tolerance = toleranceLu < 0.0 ? 0.0 : (toleranceLu > customHighestTolerance ? customHighestTolerance : toleranceLu);
        const double peak = truePeakLimitDb < customLowestPeak ? customLowestPeak
                          : (truePeakLimitDb > customHighestPeak ? customHighestPeak : truePeakLimitDb);
        const double t = displayed (target), w = displayed (tolerance), p = displayed (peak);
        return { "Custom", displayed (t - w), displayed (t + w), p, p, inf, t, true };
    }

    /** Checks measured integrated loudness (LUFS) and true peak (dBTP) against a spec. */
    inline Verdict check (const DeliverySpec& spec, double integratedLufs, double truePeakDb) noexcept
    {
        Verdict v;
        const double lufs = displayed (integratedLufs);
        const double peak = displayed (truePeakDb);
        const bool measured = std::isfinite (lufs);

        v.truePeakLimitDb = measured && lufs > spec.louderAboveLufs ? spec.louderLimitDb : spec.truePeakLimitDb;
        v.truePeakOk = ! (peak > v.truePeakLimitDb); // silence (-inf) complies
        v.truePeakMarginDb = std::isfinite (peak) ? v.truePeakLimitDb - peak : inf;

        if (! measured)
            v.loudness = Loudness::noReading;
        else if (! spec.checksLoudness)
            v.loudness = Loudness::notChecked;
        else if (lufs < spec.lowestLufs)
            v.loudness = Loudness::tooQuiet;
        else if (lufs > spec.highestLufs)
            v.loudness = Loudness::tooLoud;
        else
            v.loudness = Loudness::within;

        v.offsetLu = measured ? lufs - spec.referenceLufs : 0.0;
        return v;
    }
} // namespace delivery
} // namespace keel
