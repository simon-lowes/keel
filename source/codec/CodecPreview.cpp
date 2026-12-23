#include "CodecPreview.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace keel
{

CodecPreview::~CodecPreview()
{
    stopThread();
}

void CodecPreview::prepare (double newSampleRate, int maxBlockSize)
{
    const std::scoped_lock held (control);
    stopThread();

    sampleRate = newSampleRate;
    maxBlock = std::max (1, maxBlockSize);
    delay = static_cast<int> (std::lround (delaySeconds * sampleRate)) + maxBlock;
    fadeStep = static_cast<float> (1.0 / std::max (1.0, 0.01 * sampleRate));

    // Room for the delay twice over, and for the thread to fall well behind.
    std::size_t size = 1;
    while (size < 4 * static_cast<std::size_t> (delay))
        size *= 2;
    mask = size - 1;
    for (auto* ring : { &input, &output })
        for (auto& channel : *ring)
            channel = std::vector<std::atomic<float>> (size);
    for (std::size_t ch = 0; ch < 2; ++ch)
    {
        heardData[ch].assign (static_cast<std::size_t> (maxBlock), 0.0f);
        heardPointers[ch] = heardData[ch].data();
    }

    written = restartAt = decodedFrom = decodedTo = missed = 0;
    truePeak = 0.0f;
    feeding = false;
    position = clearedAt = 0;
    heardGain = decodedGain = 0.0f;
    startThread();
}

void CodecPreview::setCodec (int choice)
{
    const std::scoped_lock held (control);
    choice = std::clamp (choice, 0, static_cast<int> (codecChoices.size()) - 1);
    if (choice == chosen)
        return;
    stopThread();
    chosen = choice;
    startThread();
}

void CodecPreview::startThread()
{
    if (chosen == 0 || sampleRate <= 0.0)
        return;
    stopRequested = false;
    peakResetRequested = false;
    thread = std::thread ([this, choice = codecChoices[static_cast<std::size_t> (chosen)]] { work (choice); });
    running = true;
}

void CodecPreview::stopThread()
{
    running = false;
    stopRequested = true;
    if (thread.joinable())
        thread.join();
    truePeak = 0.0f;
}

//==============================================================================
void CodecPreview::work (CodecChoice choice)
{
    constexpr std::int64_t piece = 2048;
    std::vector<float> left (piece), right (piece);
    Resampler::Stereo decoded;
    std::unique_ptr<CodecStream> stream;
    std::int64_t from = 0, to = 0;

    const auto beginAt = [&] (std::int64_t start)
    {
        const float peak = stream != nullptr ? stream->getTruePeak() : 0.0f;
        stream = std::make_unique<CodecStream> (choice, sampleRate);
        truePeak = std::max (truePeak.load(), peak);
        from = to = start;
        // In this order, a reader never sees the gap between old and new as decoded.
        decodedFrom.store (start);
        decodedTo.store (start);
    };

    auto seen = restarts.load();
    // From the oldest audio still to be played, so a change of codec is heard at once.
    beginAt (std::max (restartAt.load(), written.load() - delay));

    while (! stopRequested.load())
    {
        if (const auto now = restarts.load(); now != seen)
        {
            seen = now;
            beginAt (restartAt.load());
        }
        if (peakResetRequested.exchange (false))
        {
            stream->resetPeak();
            truePeak = 0.0f;
        }

        const std::int64_t available = written.load() - from;
        if (available > static_cast<std::int64_t> (mask / 2))
        {
            beginAt (written.load()); // hopelessly late (the computer slept, say): join in again
            continue;
        }
        if (available <= 0)
        {
            std::this_thread::sleep_for (std::chrono::milliseconds (3));
            continue;
        }

        const auto count = static_cast<std::size_t> (std::min (available, piece));
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto at = (static_cast<std::size_t> (from) + i) & mask;
            left[i] = input[0][at].load (std::memory_order_relaxed);
            right[i] = input[1][at].load (std::memory_order_relaxed);
        }
        from += static_cast<std::int64_t> (count);

        decoded[0].clear();
        decoded[1].clear();
        stream->push (left.data(), right.data(), count, decoded);
        for (std::size_t i = 0; i < decoded[0].size(); ++i)
        {
            const auto at = (static_cast<std::size_t> (to) + i) & mask;
            output[0][at].store (decoded[0][i], std::memory_order_relaxed);
            output[1][at].store (decoded[1][i], std::memory_order_relaxed);
        }
        to += static_cast<std::int64_t> (decoded[0].size());
        decodedTo.store (to);
        truePeak = std::max (truePeak.load(), stream->getTruePeak());
    }
}

//==============================================================================
void CodecPreview::begin() noexcept
{
    clearedAt = position;
    decodedGain = 0.0f;
    restartAt.store (position);
    restarts.fetch_add (1);
}

void CodecPreview::reset() noexcept
{
    if (feeding)
        begin();
}

bool CodecPreview::process (const float* const* master, int numChannels, int numSamples, bool feed, bool hear) noexcept KEEL_NONBLOCKING
{
    const bool on = running.load() && feed;
    if (master == nullptr || numChannels <= 0 || numSamples <= 0 || numSamples > maxBlock)
        return false;
    if (! on && (! feed || heardGain <= 0.0f))
    {
        feeding = false;
        heardGain = 0.0f;
        return false;
    }
    if (! feeding)
    {
        feeding = true;
        begin();
    }

    const auto count = static_cast<std::size_t> (numSamples);
    for (std::size_t ch = 0; ch < 2; ++ch)
    {
        const float* source = master[std::min (static_cast<int> (ch), numChannels - 1)];
        for (std::size_t i = 0; i < count; ++i)
            input[ch][(static_cast<std::size_t> (position) + i) & mask].store (std::isfinite (source[i]) ? source[i] : 0.0f, std::memory_order_relaxed);
    }
    written.store (position + numSamples);

    std::int64_t at = position - delay;
    position += numSamples;

    // Just switched on: the master plays on until there is something this old to fade to.
    const float heardTarget = on && hear && (heardGain > 0.0f || at >= clearedAt) ? 1.0f : 0.0f;
    if (heardGain <= 0.0f && heardTarget <= 0.0f)
        return false;

    const std::int64_t decodedEnd = decodedTo.load(), decodedStart = decodedFrom.load();
    const bool ready = at >= decodedStart && at + numSamples <= decodedEnd;
    if (! ready && at >= clearedAt)
        missed.store (missed.load (std::memory_order_relaxed) + numSamples, std::memory_order_relaxed);

    for (std::size_t i = 0; i < count; ++i, ++at)
    {
        heardGain = heardTarget > heardGain ? std::min (heardTarget, heardGain + fadeStep) : std::max (heardTarget, heardGain - fadeStep);
        decodedGain = ready ? std::min (1.0f, decodedGain + fadeStep) : std::max (0.0f, decodedGain - fadeStep);
        const bool have = at >= decodedStart && at < decodedEnd;
        const auto slot = static_cast<std::size_t> (at) & mask;
        for (std::size_t ch = 0; ch < 2; ++ch)
        {
            float late = 0.0f;
            if (at >= clearedAt)
            {
                late = input[ch][slot].load (std::memory_order_relaxed);
                if (have)
                    late += decodedGain * (output[ch][slot].load (std::memory_order_relaxed) - late);
            }
            const float now = master[std::min (static_cast<int> (ch), numChannels - 1)][i];
            heardData[ch][i] = now + heardGain * (late - now);
        }
    }
    return true;
}

} // namespace keel
