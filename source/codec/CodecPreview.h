#pragma once

#include "CodecStream.h"
#include "Realtime.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace keel
{

/** Hear and meter the master as a listener gets it: encoded and decoded again.

    process() hands the master to a thread of the preview's own, which does the encoding,
    and gives back what that thread decoded of the master a fixed time ago
    (getDelaySamples(), about a quarter of a second). If the thread hasn't got that far,
    the untouched master from the same moment plays instead, so there is never a gap.
    Switching fades over about 10 ms.

    Monitoring only: the master itself is never touched, and the delay isn't part of the
    plug-in's latency. The thread exists only while a codec is chosen.

    process() and reset() are for the audio thread and are real-time safe. prepare() and
    setCodec() allocate, and wait for the thread to finish what it's on; call prepare()
    only while process() isn't running (as a host's prepare). */
class CodecPreview
{
public:
    CodecPreview() = default;
    ~CodecPreview();
    CodecPreview (const CodecPreview&) = delete;
    CodecPreview& operator= (const CodecPreview&) = delete;

    void prepare (double sampleRate, int maxBlockSize);

    /** An index into codecChoices; 0 switches it off. Cheap when nothing changes. */
    void setCodec (int choice);

    /** Drops the audio inside: playback stopped and starts afresh. */
    void reset() noexcept;

    /** Takes a block of the master (mono is encoded as stereo with both sides the same).
        `feed` false stops the preview dead, with no fade: for a bounce, which must be the
        master. `hear` false fades back to the master while still metering the codec.
        True if heard() holds something other than the master just given. */
    bool process (const float* const* master, int numChannels, int numSamples, bool feed, bool hear) noexcept KEEL_NONBLOCKING;

    /** What to play instead of the block last given to process(). */
    const float* const* heard() const noexcept { return heardPointers.data(); }

    /** Highest true peak decoded, as a gain; 0 while there's no reading. */
    float getTruePeak() const noexcept { return truePeak.load(); }
    void resetPeak() noexcept { peakResetRequested = true; }

    int getDelaySamples() const noexcept { return delay; }

    /** Samples played from the master because the thread was late, in all. */
    std::int64_t getMissedSamples() const noexcept { return missed.load(); }

    /** How far the thread has got, in samples given to process() (for tests). */
    std::int64_t getDecodedPosition() const noexcept { return decodedTo.load(); }

    static constexpr double delaySeconds = 0.25;

private:
    /** A ring both threads use; each side only touches what the other has finished with. */
    using Ring = std::array<std::vector<std::atomic<float>>, 2>;

    void startThread();
    void stopThread();
    void work (CodecChoice);

    std::mutex control; // prepare() and setCodec() only
    double sampleRate = 0.0;
    int maxBlock = 0, delay = 0, chosen = 0;
    std::size_t mask = 0;
    Ring input, output;

    std::thread thread;
    std::atomic<bool> stopRequested { false }, running { false };

    // Positions count samples given to process() since prepare().
    std::atomic<std::int64_t> written { 0 };               // audio thread: input is there up to here
    std::atomic<std::int64_t> restartAt { 0 };             // audio thread: begin again from here ...
    std::atomic<std::uint32_t> restarts { 0 };             // ... whenever this changes
    std::atomic<std::int64_t> decodedFrom { 0 }, decodedTo { 0 }; // the thread: output is there between these
    std::atomic<float> truePeak { 0.0f };
    std::atomic<bool> peakResetRequested { false };
    std::atomic<std::int64_t> missed { 0 };

    // Audio thread only.
    void begin() noexcept;
    bool feeding = false;
    std::int64_t position = 0, clearedAt = 0;
    float heardGain = 0.0f, decodedGain = 0.0f, fadeStep = 1.0f;
    std::array<std::vector<float>, 2> heardData;
    std::array<const float*, 2> heardPointers {};
};

} // namespace keel
