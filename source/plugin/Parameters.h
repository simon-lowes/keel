#pragma once

namespace keel::ids
{
    // Parameter IDs are saved in sessions: never rename one.
    inline constexpr const char* input = "input";
    inline constexpr const char* ceiling = "ceiling";
    inline constexpr const char* attack = "attack";
    inline constexpr const char* hold = "hold";
    inline constexpr const char* release = "release";
    inline constexpr const char* oversampling = "oversampling";
    inline constexpr const char* truePeak = "truePeak";
    inline constexpr const char* truePeakGrid = "truePeakGrid";
    inline constexpr const char* lowEndHold = "lowEndHold";
    inline constexpr const char* releaseAdapt = "releaseAdapt";
    inline constexpr const char* ride = "ride";
    inline constexpr const char* stereoLink = "stereoLink";
    inline constexpr const char* lowBandLink = "lowBandLink";
    inline constexpr const char* lowWeight = "lowWeight";
    inline constexpr const char* midWeight = "midWeight";
    inline constexpr const char* highWeight = "highWeight";
    inline constexpr const char* msLink = "msLink";
    inline constexpr const char* clipBalance = "clipBalance";
    inline constexpr const char* clipKnee = "clipKnee";

    // M6: macros and listening.
    inline constexpr const char* punchDensity = "punchDensity";
    inline constexpr const char* lowEndStability = "lowEndStability";
    inline constexpr const char* edge = "edge";
    inline constexpr const char* listen = "listen";
    inline constexpr const char* preview = "preview";
    inline constexpr const char* previewTarget = "previewTarget";

    // M7: dither.
    inline constexpr const char* dither = "dither";
    inline constexpr const char* ditherShaping = "ditherShaping";
    // Which shape Shaped uses: Gentle (first-order, as before) or Hearing.
    inline constexpr const char* ditherShape = "ditherShape";

    // Fine peak detection in the fast stage.
    inline constexpr const char* finePeaks = "finePeaks";

    // True peak bounded per grid interval, so less headroom goes unused (TruePeakStage).
    inline constexpr const char* tightTruePeak = "tightTruePeak";

    // Removes DC offset before the limiter (DcFilter). Off by default.
    inline constexpr const char* dcFilter = "dcFilter";

    // Clipper's anti-aliasing in closed form at every oversampling factor. Off by default.
    inline constexpr const char* exactClip = "exactClip";

    // Delivery check: meters the master against a published spec. Never changes the audio.
    inline constexpr const char* deliveryCheck = "deliveryCheck";
    // Delivery check's Custom choice: target loudness, tolerance either side, true-peak limit.
    inline constexpr const char* deliveryTarget = "deliveryTarget";
    inline constexpr const char* deliveryTolerance = "deliveryTolerance";
    inline constexpr const char* deliveryPeak = "deliveryPeak";

    // How far ahead the peak stage looks, and so the latency. Defaults to the full
    // 5 ms Keel always used; not part of any style, so choosing a style keeps it.
    inline constexpr const char* lookahead = "lookahead";

    // External key: the limiter also listens to the side-chain input, scaled by
    // Key Gain (LimiterChain). Off by default; not part of any style.
    inline constexpr const char* keyInput = "keyInput";
    inline constexpr const char* keyGain = "keyGain";
    // Key Low End: with a key, the low-end hold and low-band link time themselves
    // from the key's bass (LimiterChain). Off by default; not part of any style.
    inline constexpr const char* keyLowEnd = "keyLowEnd";
    // Steady link: below Stereo Link 100%, how far the channels share the slow
    // part of their gain (sustained reduction), leaving each peak to its own
    // channel. 0% (the default) is how Keel played before. In no style.
    inline constexpr const char* steadyLink = "steadyLink";

    // Aim: moves Input until the master's integrated loudness reaches Aim Target
    // (LoudnessAim). Off by default; it only ever moves the Input control.
    inline constexpr const char* aim = "aim";
    inline constexpr const char* aimTarget = "aimTarget";

    // Codec preview: plays (and meters) the master encoded and decoded again
    // (CodecPreview). Off by default; monitoring only, never in a bounce.
    inline constexpr const char* codecPreview = "codecPreview";
} // namespace keel::ids
