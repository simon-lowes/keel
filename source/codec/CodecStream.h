#pragma once

#include "Resampler.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace keel
{

/** A codec and its setting. The order is saved in sessions: only ever append. */
struct CodecChoice
{
    enum class Kind
    {
        off,
        opus,
        vorbis
    };

    const char* name;
    Kind kind;
    int kbps;             // nominal, stereo
    float vorbisQuality;  // Vorbis's own scale, where 0.1 is "q1"
};

inline constexpr std::array<CodecChoice, 7> codecChoices {{
    { "No codec", CodecChoice::Kind::off, 0, 0.0f },
    { "Opus 96k", CodecChoice::Kind::opus, 96, 0.0f },
    { "Opus 128k", CodecChoice::Kind::opus, 128, 0.0f },
    { "Opus 192k", CodecChoice::Kind::opus, 192, 0.0f },
    { "Vorbis 96k", CodecChoice::Kind::vorbis, 96, 0.2f },
    { "Vorbis 160k", CodecChoice::Kind::vorbis, 160, 0.5f },
    { "Vorbis 320k", CodecChoice::Kind::vorbis, 320, 0.9f },
}};

/** Encodes stereo audio and decodes it again, piece by piece, at any sample rate.

    The output lines up with the input: sample k out is sample k in, after the codec
    (the codec's own delay is taken off). It comes out later, once the codec has the input
    it needs. Opus always works at 48 kHz; Vorbis works at 44.1 kHz for that family of
    rates and 48 kHz for the rest, as music is delivered.

    Decoding is in floating point, so peaks over full scale survive to be measured, as
    they would clip in a player. For the codec preview's own thread: it allocates. */
class CodecStream
{
public:
    CodecStream (const CodecChoice&, double sampleRate);
    ~CodecStream();

    /** False if the codec couldn't be set up; push() then gives nothing. */
    bool isValid() const noexcept;

    /** Appends to `output` what has come through so far. */
    void push (const float* left, const float* right, std::size_t count, Resampler::Stereo& output);

    /** Highest true peak decoded since the start or resetPeak(), as a gain (1 is 0 dBTP). */
    float getTruePeak() const noexcept;
    void resetPeak() noexcept;

    /** Size of everything encoded so far, in bytes. */
    std::int64_t getEncodedBytes() const noexcept;

    /** The rate the codec works at for a given sample rate. */
    static double codecRateFor (CodecChoice::Kind, double sampleRate) noexcept;

private:
    struct Codec;
    struct OpusCodec;
    struct VorbisCodec;

    std::unique_ptr<Codec> codec;
    Resampler toCodec, fromCodec;
    Resampler::Stereo encodeInput, decoded;
};

} // namespace keel
