#pragma once

#include "Clipper.h"
#include "DcFilter.h"
#include "Dither.h"
#include "Oversampler.h"
#include "PeakLimiter.h"
#include "Realtime.h"
#include "SlowStage.h"
#include "TruePeakStage.h"

#include <array>
#include <cstdint>
#include <vector>

namespace keel
{

/** The whole limiter: optional DC filter, slow stage, oversample, clipper, fast peak stage,
    downsample, safety stage, optional dither.

    The DC filter (off by default) is the one part that filters the audio: it
    removes offset before the slow stage, so with it on the chain no longer
    nulls below about 20 Hz. It adds no latency.

    The slow stage rides the level gently at the base rate (no latency), then the
    fast stage catches whatever peaks remain.

    The peak stage runs at the oversampled rate, so it already catches most of
    what lies between base-rate samples. Downsampling can still overshoot a little,
    so a safety stage follows whenever there's something to catch: a true-peak
    stage in true-peak mode, or a sample-peak one when oversampling is on.

    Detection weights and M/S link shape what the slow stage reacts to; the
    stereo link shapes how the fast stage shares gain between channels. None of
    them filters the audio, so at zero gain reduction the chain still nulls. The
    safety stage stays linked: it only catches the little that gets past.

    The clipper (off by default) shaves peaks before the fast stage, at the
    oversampled rate, with ADAA. Clip balance sets its threshold: 0 switches it
    off, 1 puts it right at the fast stage's target so the clipper takes all the
    peak reduction and the limiter only tidies up; in between, the threshold
    sits up to clipRangeDb above the target and the limiter takes the rest.
    The clipper adds no latency and leaves anything below its knee untouched.

    External key (optional): process() can take a second signal, the key, that
    the limiter listens to as well as the audio. The slow stage reads the larger
    of the two levels and turns the key down with the audio; the key is then
    oversampled like the audio, and the fast stage
    takes the lower of the gain the audio needs and the gain the key would need
    (each sample, linked across channels), so the key lines up with the audio it
    arrives beside. The key can only add gain reduction: the clipper and the
    safety stage never see it, and the fast stage's ceiling argument holds for any
    lower need (see PeakLimiter), so the ceiling is untouched. Key Gain scales the
    key's level first. With no key passed, the chain is exactly as before.
    Key Low End (off by default) has the fast stage's low-end hold and low-band
    link time themselves from the key's bass rather than the audio's: two
    instances keyed by the same sum then hold alike and move as one. The hold
    only widens the fast stage's minimum window, so the ceiling holds here too.

    Everything for every oversampling factor and detector is built in prepare(),
    so switching between them later allocates nothing. Latency is exact and
    changes with the factor, the true-peak setting and the look-ahead (which
    prepare() sets the longest of and Settings::lookaheadSeconds can shorten).
*/
class LimiterChain
{
public:
    struct Settings
    {
        double ceiling = 1.0;         // linear
        // How far ahead the fast stage sees, and so the latency: 0 (or anything at or
        // above it) is the full look-ahead given to prepare(), how Keel always played;
        // shorter cuts latency and caps the attack at the look-ahead (see PeakLimiter).
        double lookaheadSeconds = 0.0;
        double attackSeconds = 0.0015;
        double holdSeconds = 0.0;
        double releaseSeconds = 0.05;
        double lowEndHold = 0.0;        // 0..1, see PeakLimiter
        double releaseAdaptivity = 0.0; // 0..1, both stages
        double ride = 0.0;              // 0..1: slow stage amount
        double rideReleaseSeconds = 0.25;
        int oversampling = 1;         // 1, 2, 4, 8, 16 or 32
        bool truePeak = false;
        int truePeakFactor = 8;       // detector grid: 4, 8 or 16
        // True peak only: bound each grid interval's peak instead of aiming the
        // whole grid margin low (see TruePeakStage), so less headroom goes
        // unused. Off by default: it's how Keel played before.
        bool tightTruePeak = false;

        // Fast stage also catches the crest between its samples, so the gain on
        // steady high-frequency content doesn't wobble with the sample phase
        // (see PeakLimiter). Off by default: it's how Keel played before.
        bool finePeaks = false;

        // Remove DC offset before anything else (see DcFilter). Off by default:
        // it's how Keel played before.
        bool dcFilter = false;

        // Clipper: second-order anti-aliasing in closed form at every oversampling
        // factor, not only at 32x (see Clipper::setExactPieces). Cuts aliasing at
        // 8x and 16x by up to 25 dB. Off by default: it's how Keel played before.
        bool exactClip = false;

        // Fast stage: 1 one gain for all channels; below 1 each channel limits
        // more on its own, with bass pulling the link back up (lowBandLink).
        double stereoLink = 1.0;
        double lowBandLink = 1.0;
        // Fast stage, below stereo link 1: how far the channels share the slow
        // part of their gain (sustained reduction), leaving each peak to its own
        // channel. 0 (the default): not at all, as before. See PeakLimiter.
        double steadyLink = 0.0;

        // Slow stage detection: region weights (0..4, 1 neutral) and how much
        // the side signal counts (0..1). See SlowStage.
        double lowWeight = 1.0;
        double midWeight = 1.0;
        double highWeight = 1.0;
        double msLink = 1.0;

        // Clipper before the fast stage. 0 balance: off.
        double clipBalance = 0.0; // 0..1
        double clipKnee = 0.0;    // 0 hard .. 1 soft
        int clipOrder = 2;        // ADAA order: 2 (default) or 1 (0: plain, for measurement only)

        // External key: its level is multiplied by this before the limiter reads
        // it (linear). Used only when process() is given a key.
        double keyGain = 1.0;
        // With a key: the fast stage's low-end hold and low-band link measure
        // the bass in the key instead of the audio, so instances keyed alike
        // hold alike. Off: they measure the audio, as before.
        bool keyLowEnd = false;

        // Dither to a word length at the very end. 0: off (the default).
        int ditherBits = 0;
        bool ditherShaping = false;
        // With shaping on: 0 gentle (first-order, how Keel always shaped), 1 hearing
        // (follows the threshold of hearing; see Dither).
        int ditherShape = 0;

        bool operator== (const Settings&) const = default;
    };

    /** How far under the ceiling the limiter aims when dither is on, in LSBs:
        dither moves a sample at most Dither::deviationLsb, so this leaves room
        for that and for the peaks it adds between samples. */
    static constexpr double ditherMarginLsb = 8.0;
    /** The same for the hearing shape, which moves a sample further (Dither::hearingDeviationLsb). */
    static constexpr double hearingDitherMarginLsb = 24.0;

    static Dither::Shape ditherShapeFor (const Settings& s) noexcept;

    /** The level the limiting stages aim for (the ceiling, less room for dither). */
    static double limitTargetFor (const Settings& s) noexcept;

    static constexpr double clipRangeDb = 12.0;

    /** The clipper's threshold for these settings relative to the fast stage's target (linear, >= 1). */
    static double clipThresholdFor (const Settings& s) noexcept;

    static constexpr int maxOversampling = 32;

    void prepare (double sampleRate, int numChannels, int maxBlockSize, double lookaheadSeconds, double maxHoldSeconds);
    void reset() noexcept;

    /** Takes effect at once; changing oversampling or true peak resets the filters. */
    void setSettings (const Settings& newSettings) noexcept;
    const Settings& getSettings() const noexcept { return settings; }

    void process (float* const* channels, int numChannels, int numSamples) noexcept KEEL_NONBLOCKING;

    /** As process(), also listening to an external key (keyChannels channels,
        numSamples each, read only; at most the channel count given to prepare()
        is used). nullptr or no channels: exactly process() without a key. */
    void process (float* const* channels, int numChannels, int numSamples, const float* const* key, int keyChannels) noexcept KEEL_NONBLOCKING;

    int getLatencySamples() const noexcept;

    /** Latency the given settings would have (for reporting before switching). */
    int latencyFor (const Settings& candidate) const noexcept;

    /** Total gain (slow times fast stage) applied most recently (linear). */
    float getCurrentGain() const noexcept;

    /** The fast stage now in use (for its hold and bass-period readouts). */
    const PeakLimiter& getPeakStage() const noexcept { return *peak; }

    std::uint64_t getSafetyCatches() const noexcept;

private:
    /** Look-ahead in base-rate samples for these settings (1 to the prepared length). */
    int lookaheadFor (const Settings& s) const noexcept;

    static int factorIndex (int factor) noexcept;   // 1, 2, 4, 8, 16, 32 -> 0..5
    static int detectorIndex (int factor) noexcept; // 1, 4, 8, 16 -> 0..3
    bool safetyActive (const Settings& s) const noexcept { return s.truePeak || s.oversampling > 1; }
    int safetyFactor (const Settings& s) const noexcept { return s.truePeak ? s.truePeakFactor : 1; }
    static double safetyMarginFor (const Settings& s) noexcept;
    void applySettings (bool structural) noexcept;

    double sampleRate = 44100.0;
    int channelCount = 1, maxBlock = 512, maxLookaheadBase = 1;

    Settings settings;
    DcFilter dcFilter;
    SlowStage slowStage;
    Clipper clipper;
    bool clipperOn = false;
    Dither dither;
    Oversampler oversampler;
    Oversampler keyOversampler;               // the key's own copy, upsampling only
    std::vector<float> keyLevel, keyLimit;    // base-rate level, oversampled gain limit
    std::vector<float> keyPeak;               // oversampled key level, for Key Low End
    std::vector<double> keyMono;              // oversampled key mono average, for Key Low End
    std::vector<double> slowGains;            // the slow stage's gain per base-rate sample
    std::vector<std::vector<float>> keyScaled; // key after Key Gain and the slow stage's gain
    bool keyRunning = false;
    std::array<PeakLimiter, 6> peakStages;     // one per oversampling factor
    std::array<TruePeakStage, 4> safetyStages; // one per detector factor
    PeakLimiter* peak = nullptr;
    TruePeakStage* safety = nullptr;
};

} // namespace keel
