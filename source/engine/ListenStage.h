#pragma once

#include "DcFilter.h"
#include "DistortionMeter.h"
#include "LoudnessMeter.h"
#include "Realtime.h"

#include <vector>

namespace keel
{

/** What you hear: the master, a level-matched compare against the input, or the
    delta, optionally normalised as a streaming service would play it.

    - Output: the processed signal, untouched (bit for bit, once any switch has
      faded in).
    - Compare: the unprocessed input, delayed by the plug-in's latency so it lines
      up, and turned to the same short-term loudness (BS.1770) as the output. You
      hear what the processing does, not that it's louder.
    - Delta: input (with the input gain) minus output, delayed to line up: what the
      limiter takes away. Silent when nothing is being limited.
    - Streaming preview: Output or Compare turned to a loudness target the way the
      big services normalise: louder masters are turned down; quieter ones are
      turned up only as far as the true peak allows (peakLimitDb, -1 dBTP).

    - Bypass (the host's): the input exactly as it came in, delayed by the latency
      the host compensates for, whatever the mode or preview.

    Switches fade over about 10 ms, so they never click. The stage also meters the
    aligned input and the output (before any listening gain), so the output meter
    always shows the real master, and reads the master's distortion against the
    aligned input (DistortionMeter). With the DC filter on, that input goes
    through its own copy of the filter first, so the reading leaves out what the
    filter does on purpose (the reading pauses for a second after it's switched,
    while the two copies settle together).

    Call captureDry() with the unprocessed input, process the block, then render()
    with the processed block. Real-time safe: prepare() allocates; nothing else does.
*/
class ListenStage
{
public:
    enum class Mode
    {
        output,
        compare,
        delta
    };

    struct Settings
    {
        Mode mode = Mode::output;
        bool preview = false;
        double previewTargetLufs = -14.0;
        double peakLimitDb = -1.0;
        double inputGain = 1.0; // linear, for Delta
        bool dcFilter = false;  // the chain's DC filter is on (for the distortion reading only)
        bool bypass = false;    // the host's bypass: overrides mode and preview

        /** Played in the master's place (one pointer per channel), after everything here has
            metered the real one: the codec preview's. Null for the master itself. */
        const float* const* heardInstead = nullptr;
    };

    void prepare (double sampleRate, int numChannels, int maxBlockSize, int maxDelaySamples);
    void reset() noexcept;

    /** Clears integrated loudness, range and peaks on both meters, and the overall distortion reading. */
    void resetIntegrated() noexcept;

    /** Drops the audio held inside (playback stopped and starts afresh); the readings, and
        the gains Compare and the preview have found, stay. */
    void clearAudio() noexcept;

    void captureDry (const float* const* input, int numChannels, int numSamples) noexcept KEEL_NONBLOCKING;

    /** `delaySamples` is the processing's latency; it must not exceed prepare()'s maximum. */
    void render (float* const* wet, int numChannels, int numSamples, int delaySamples, const Settings&) noexcept KEEL_NONBLOCKING;

    const LoudnessMeter& getInputMeter() const noexcept { return inputMeter; }
    const LoudnessMeter& getOutputMeter() const noexcept { return outputMeter; }
    const DistortionMeter& getDistortionMeter() const noexcept { return distortionMeter; }

    /** Gain Compare puts on the input (dB, smoothed). */
    double getMatchGainDb() const noexcept { return matchDb; }

    /** Gain the streaming preview applies (dB, smoothed); 0 when it's off. */
    double getPreviewGainDb() const noexcept { return previewDb; }

    /** The preview gain for given output loudness and true peak (dB); public for testing. */
    static double previewGainFor (double loudness, double truePeakDb, double targetLufs, double peakLimitDb) noexcept;

private:
    double sampleRate = 48000.0;
    int channelCount = 1, maxBlock = 512, maxDelay = 0;
    int ringSize = 1, writePos = 0;

    std::vector<std::vector<float>> ring, dry, reference;
    std::vector<float*> dryPointers, referencePointers;

    LoudnessMeter inputMeter, outputMeter;
    DistortionMeter distortionMeter;
    DcFilter referenceDc;
    int lastDelay = -1;
    bool lastDcFilter = false;

    double matchDb = 0.0, previewDb = 0.0;
    double wetGain = 1.0, dryGain = 0.0; // current, faded towards the targets
    double fadeCoefficient = 0.0, levelCoefficient = 0.0;
};

} // namespace keel
