#include "ListenStage.h"

#include <algorithm>
#include <cmath>

namespace keel
{

namespace
{
    constexpr double fadeSeconds = 0.01;
    constexpr double levelSeconds = 0.3;   // smooths the meters' 100 ms steps
    constexpr double minMatchDb = -40.0, maxMatchDb = 24.0;
    constexpr double maxPreviewBoostDb = 24.0;

    double toGain (double db) noexcept { return std::pow (10.0, db / 20.0); }

    bool audible (double loudness) noexcept { return std::isfinite (loudness) && loudness > -70.0; }

    /** One step of a one-pole follower that lands exactly on its target once close. */
    double follow (double current, double target, double coefficient, double snap) noexcept
    {
        current += (target - current) * coefficient;
        return std::abs (target - current) < snap ? target : current;
    }
}

void ListenStage::prepare (double newSampleRate, int numChannels, int maxBlockSize, int maxDelaySamples)
{
    if (! std::isfinite (newSampleRate) || newSampleRate < 8000.0)
        newSampleRate = 48000.0;
    else
        newSampleRate = std::min (newSampleRate, 768000.0);

    sampleRate = newSampleRate;
    channelCount = std::max (numChannels, 1);
    maxBlock = std::max (maxBlockSize, 1);
    maxDelay = std::max (maxDelaySamples, 0);
    ringSize = maxDelay + maxBlock + 1;

    ring.assign (static_cast<std::size_t> (channelCount), std::vector<float> (static_cast<std::size_t> (ringSize), 0.0f));
    dry.assign (static_cast<std::size_t> (channelCount), std::vector<float> (static_cast<std::size_t> (maxBlock), 0.0f));
    dryPointers.resize (static_cast<std::size_t> (channelCount));
    for (std::size_t ch = 0; ch < dry.size(); ++ch)
        dryPointers[ch] = dry[ch].data();
    reference = dry;
    referencePointers.resize (static_cast<std::size_t> (channelCount));
    for (std::size_t ch = 0; ch < reference.size(); ++ch)
        referencePointers[ch] = reference[ch].data();
    referenceDc.prepare (sampleRate, channelCount);

    inputMeter.prepare (sampleRate, channelCount);
    outputMeter.prepare (sampleRate, channelCount);
    distortionMeter.prepare (sampleRate, channelCount);

    fadeCoefficient = 1.0 - std::exp (-1.0 / (fadeSeconds * sampleRate));
    levelCoefficient = 1.0 / (levelSeconds * sampleRate); // per sample; scaled per block below
    reset();
}

void ListenStage::reset() noexcept
{
    for (auto& channel : ring)
        std::fill (channel.begin(), channel.end(), 0.0f);
    writePos = 0;
    inputMeter.reset();
    outputMeter.reset();
    distortionMeter.reset();
    referenceDc.reset();
    lastDelay = -1;
    lastDcFilter = false;
    matchDb = previewDb = 0.0;
    wetGain = 1.0;
    dryGain = 0.0;
}

void ListenStage::resetIntegrated() noexcept
{
    inputMeter.resetIntegrated();
    outputMeter.resetIntegrated();
    distortionMeter.resetOverall();
}

void ListenStage::clearAudio() noexcept
{
    for (auto& channel : ring)
        std::fill (channel.begin(), channel.end(), 0.0f);
    inputMeter.clearAudio();
    outputMeter.clearAudio();
    distortionMeter.pause (0);
    referenceDc.reset();
}

void ListenStage::captureDry (const float* const* input, int numChannels, int numSamples) noexcept KEEL_NONBLOCKING
{
    if (input == nullptr || numChannels <= 0 || numSamples <= 0)
        return;

    const int n = std::min (numSamples, maxBlock);
    for (int ch = 0; ch < channelCount; ++ch)
    {
        auto& channel = ring[static_cast<std::size_t> (ch)];
        const float* source = input[std::min (ch, numChannels - 1)];
        int pos = writePos;
        for (int i = 0; i < n; ++i)
        {
            channel[static_cast<std::size_t> (pos)] = source[i];
            if (++pos == ringSize)
                pos = 0;
        }
    }
}

double ListenStage::previewGainFor (double loudness, double truePeakDb, double targetLufs, double peakLimitDb) noexcept
{
    if (! audible (loudness))
        return 0.0;

    double gain = targetLufs - loudness;
    if (gain > 0.0)
    {
        // Quieter masters are only turned up as far as the true peak allows.
        const double headroom = std::isfinite (truePeakDb) ? peakLimitDb - truePeakDb : maxPreviewBoostDb;
        gain = std::min ({ gain, std::max (0.0, headroom), maxPreviewBoostDb });
    }
    return gain;
}

void ListenStage::render (float* const* wet, int numChannels, int numSamples, int delaySamples, const Settings& settings) noexcept KEEL_NONBLOCKING
{
    if (numSamples <= 0)
        return;

    const int n = std::min (numSamples, maxBlock);
    const int channels = (wet != nullptr && numChannels > 0) ? std::min (numChannels, channelCount) : 0;
    const int delay = std::clamp (delaySamples, 0, maxDelay);

    // The input, lined up with the processed output.
    int readStart = writePos - delay;
    if (readStart < 0)
        readStart += ringSize;
    for (int ch = 0; ch < channelCount; ++ch)
    {
        const auto& channel = ring[static_cast<std::size_t> (ch)];
        float* out = dryPointers[static_cast<std::size_t> (ch)];
        int pos = readStart;
        for (int i = 0; i < n; ++i)
        {
            out[i] = channel[static_cast<std::size_t> (pos)];
            if (++pos == ringSize)
                pos = 0;
        }
    }
    writePos = (writePos + n) % ringSize;

    inputMeter.process (dryPointers.data(), channelCount, n);
    if (channels > 0)
        outputMeter.process (wet, channels, n);

    // Input and output stop lining up while a latency change works through.
    if (delay != lastDelay)
    {
        distortionMeter.pause (std::max (delay, lastDelay));
        lastDelay = delay;
    }

    // The DC filter's own work isn't distortion: the reference gets the same filter.
    // Switched, the chain's copy acts `delay` samples ahead of this one; give both a
    // second to settle together.
    if (settings.dcFilter != lastDcFilter)
    {
        distortionMeter.pause (delay + static_cast<int> (sampleRate));
        lastDcFilter = settings.dcFilter;
    }
    referenceDc.setEnabled (settings.dcFilter);
    const float* const* measuredInput = dryPointers.data();
    if (referenceDc.isActive())
    {
        for (int ch = 0; ch < channelCount; ++ch)
            std::copy_n (dry[static_cast<std::size_t> (ch)].data(), n, reference[static_cast<std::size_t> (ch)].data());
        referenceDc.process (referencePointers.data(), channelCount, n);
        measuredInput = referencePointers.data();
    }
    if (channels > 0)
        distortionMeter.process (measuredInput, wet, channels, n);

    // Loudness match and preview gain, smoothed over the meters' steps.
    const double blockCoefficient = std::min (1.0, levelCoefficient * n);
    const double in = inputMeter.getShortTerm(), out = outputMeter.getShortTerm();
    const double matchTarget = audible (in) && audible (out) ? std::clamp (out - in, minMatchDb, maxMatchDb) : matchDb;
    matchDb = follow (matchDb, matchTarget, blockCoefficient, 1.0e-6);

    double previewTarget = 0.0;
    if (settings.preview && settings.mode != Mode::delta)
    {
        const double integrated = outputMeter.getIntegrated();
        const double loudness = audible (integrated) ? integrated : out;
        previewTarget = previewGainFor (loudness, outputMeter.getTruePeakDb(), settings.previewTargetLufs, settings.peakLimitDb);
    }
    previewDb = follow (previewDb, previewTarget, blockCoefficient, 1.0e-6);

    const double preview = previewDb == 0.0 ? 1.0 : toGain (previewDb);
    double wetTarget = preview, dryTarget = 0.0;
    switch (settings.mode)
    {
        case Mode::output:
            break;
        case Mode::compare:
            wetTarget = 0.0;
            dryTarget = toGain (matchDb) * preview;
            break;
        case Mode::delta:
            wetTarget = -1.0;
            dryTarget = settings.inputGain;
            break;
    }
    if (settings.bypass)
    {
        wetTarget = 0.0;
        dryTarget = 1.0;
    }

    if (settings.heardInstead != nullptr)
        for (int ch = 0; ch < channels; ++ch)
            std::copy_n (settings.heardInstead[ch], n, wet[ch]);

    // The master untouched: nothing to do.
    if (wetGain == 1.0 && dryGain == 0.0 && wetTarget == 1.0 && dryTarget == 0.0)
        return;

    for (int i = 0; i < n; ++i)
    {
        wetGain = follow (wetGain, wetTarget, fadeCoefficient, 1.0e-7);
        dryGain = follow (dryGain, dryTarget, fadeCoefficient, 1.0e-7);
        const auto w = static_cast<float> (wetGain), d = static_cast<float> (dryGain);
        for (int ch = 0; ch < channels; ++ch)
            wet[ch][i] = w * wet[ch][i] + d * dry[static_cast<std::size_t> (ch)][static_cast<std::size_t> (i)];
    }
}

} // namespace keel
