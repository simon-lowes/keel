#include "CodecStream.h"

#include "TruePeakInterpolator.h"

#include <opus.h>
#include <vorbis/codec.h>
#include <vorbis/vorbisenc.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace keel
{

struct CodecStream::Codec
{
    Codec() { interpolator.prepare (2, 8, 48, 100.0); }
    virtual ~Codec() = default;

    /** Takes all of `input` it can use (removing it) and appends what it decodes. */
    virtual void run (Resampler::Stereo& input, Resampler::Stereo& output) = 0;

    void emit (const float* left, const float* right, std::size_t stride, std::size_t count, Resampler::Stereo& output)
    {
        for (std::size_t i = 0; i < count; ++i)
        {
            const float l = left[i * stride], r = right[i * stride];
            peak = std::max ({ peak, interpolator.push (0, l), interpolator.push (1, r) });
            output[0].push_back (l);
            output[1].push_back (r);
        }
    }

    TruePeakInterpolator interpolator;
    float peak = 0.0f;
    std::int64_t bytes = 0;
    bool valid = false;
};

//==============================================================================
struct CodecStream::OpusCodec final : CodecStream::Codec
{
    static constexpr int frame = 960; // 20 ms, Opus's usual

    explicit OpusCodec (int kbps)
    {
        int error = OPUS_OK;
        encoder = opus_encoder_create (48000, 2, OPUS_APPLICATION_AUDIO, &error);
        if (error != OPUS_OK || encoder == nullptr)
            return;
        decoder = opus_decoder_create (48000, 2, &error);
        if (error != OPUS_OK || decoder == nullptr)
            return;
        opus_int32 lookahead = 0;
        valid = opus_encoder_ctl (encoder, OPUS_SET_BITRATE (kbps * 1000)) == OPUS_OK
                && opus_encoder_ctl (encoder, OPUS_GET_LOOKAHEAD (&lookahead)) == OPUS_OK;
        toSkip = static_cast<std::size_t> (std::max<opus_int32> (0, lookahead));
    }

    ~OpusCodec() override
    {
        opus_encoder_destroy (encoder);
        opus_decoder_destroy (decoder);
    }

    OpusCodec (const OpusCodec&) = delete;
    OpusCodec& operator= (const OpusCodec&) = delete;

    void run (Resampler::Stereo& input, Resampler::Stereo& output) override
    {
        std::size_t at = 0;
        for (; at + frame <= input[0].size(); at += frame)
        {
            for (std::size_t i = 0; i < frame; ++i)
            {
                pcm[2 * i] = input[0][at + i];
                pcm[2 * i + 1] = input[1][at + i];
            }
            const auto size = opus_encode_float (encoder, pcm.data(), frame, packet.data(), static_cast<opus_int32> (packet.size()));
            bytes += std::max<opus_int32> (0, size);
            // A packet that failed is concealed, as a player would.
            const int count = opus_decode_float (decoder, size > 0 ? packet.data() : nullptr, std::max<opus_int32> (0, size), pcm.data(), frame, 0);
            if (count <= 0)
                continue;
            const auto got = static_cast<std::size_t> (count), skip = std::min (toSkip, got);
            toSkip -= skip;
            emit (pcm.data() + 2 * skip, pcm.data() + 2 * skip + 1, 2, got - skip, output);
        }
        for (auto& channel : input)
            channel.erase (channel.begin(), channel.begin() + static_cast<std::ptrdiff_t> (at));
    }

    OpusEncoder* encoder = nullptr;
    OpusDecoder* decoder = nullptr;
    std::size_t toSkip = 0;
    std::array<float, 2 * frame> pcm {};
    std::array<unsigned char, 4000> packet {};
};

//==============================================================================
struct CodecStream::VorbisCodec final : CodecStream::Codec
{
    VorbisCodec (double rate, float quality)
    {
        vorbis_info_init (&encoderInfo);
        vorbis_info_init (&decoderInfo);
        vorbis_comment_init (&encoderComment);
        vorbis_comment_init (&decoderComment);

        if (vorbis_encode_init_vbr (&encoderInfo, 2, std::lround (rate), quality) != 0)
            return;
        encoderReady = vorbis_analysis_init (&encoder, &encoderInfo) == 0;
        if (! encoderReady)
            return;
        vorbis_block_init (&encoder, &encoderBlock);

        // The decoder is set up from the encoder's own three header packets, as from a file.
        ogg_packet headers[3];
        if (vorbis_analysis_headerout (&encoder, &encoderComment, &headers[0], &headers[1], &headers[2]) != 0)
            return;
        for (auto& header : headers)
            if (vorbis_synthesis_headerin (&decoderInfo, &decoderComment, &header) != 0)
                return;
        decoderReady = vorbis_synthesis_init (&decoder, &decoderInfo) == 0;
        if (! decoderReady)
            return;
        vorbis_block_init (&decoder, &decoderBlock);
        valid = true;
    }

    ~VorbisCodec() override
    {
        if (decoderReady)
        {
            vorbis_block_clear (&decoderBlock);
            vorbis_dsp_clear (&decoder);
        }
        if (encoderReady)
        {
            vorbis_block_clear (&encoderBlock);
            vorbis_dsp_clear (&encoder);
        }
        vorbis_comment_clear (&decoderComment);
        vorbis_comment_clear (&encoderComment);
        vorbis_info_clear (&decoderInfo);
        vorbis_info_clear (&encoderInfo);
    }

    VorbisCodec (const VorbisCodec&) = delete;
    VorbisCodec& operator= (const VorbisCodec&) = delete;

    void run (Resampler::Stereo& input, Resampler::Stereo& output) override
    {
        for (std::size_t at = 0; at < input[0].size();)
        {
            const std::size_t count = std::min<std::size_t> (1024, input[0].size() - at);
            float** buffer = vorbis_analysis_buffer (&encoder, static_cast<int> (count));
            for (std::size_t ch = 0; ch < 2; ++ch)
                std::copy_n (input[ch].data() + at, count, buffer[ch]);
            vorbis_analysis_wrote (&encoder, static_cast<int> (count));
            at += count;

            while (vorbis_analysis_blockout (&encoder, &encoderBlock) == 1)
            {
                vorbis_analysis (&encoderBlock, nullptr);
                vorbis_bitrate_addblock (&encoderBlock);
                ogg_packet encoded;
                while (vorbis_bitrate_flushpacket (&encoder, &encoded) == 1)
                {
                    bytes += encoded.bytes;
                    decode (encoded, output);
                }
            }
        }
        input[0].clear();
        input[1].clear();
    }

    void decode (ogg_packet& encoded, Resampler::Stereo& output)
    {
        if (vorbis_synthesis (&decoderBlock, &encoded) == 0)
            vorbis_synthesis_blockin (&decoder, &decoderBlock);
        float** pcm = nullptr;
        for (int count = 0; (count = vorbis_synthesis_pcmout (&decoder, &pcm)) > 0;)
        {
            emit (pcm[0], pcm[1], 1, static_cast<std::size_t> (count), output);
            vorbis_synthesis_read (&decoder, count);
        }
    }

    vorbis_info encoderInfo {}, decoderInfo {};
    vorbis_comment encoderComment {}, decoderComment {};
    vorbis_dsp_state encoder {}, decoder {};
    vorbis_block encoderBlock {}, decoderBlock {};
    bool encoderReady = false, decoderReady = false;
};

//==============================================================================
double CodecStream::codecRateFor (CodecChoice::Kind kind, double sampleRate) noexcept
{
    if (kind == CodecChoice::Kind::vorbis && std::llround (sampleRate) % 11025 == 0)
        return 44100.0;
    return 48000.0;
}

CodecStream::CodecStream (const CodecChoice& choice, double sampleRate)
    : toCodec (sampleRate, codecRateFor (choice.kind, sampleRate)), fromCodec (codecRateFor (choice.kind, sampleRate), sampleRate)
{
    if (choice.kind == CodecChoice::Kind::opus)
        codec = std::make_unique<OpusCodec> (choice.kbps);
    else if (choice.kind == CodecChoice::Kind::vorbis)
        codec = std::make_unique<VorbisCodec> (codecRateFor (choice.kind, sampleRate), choice.vorbisQuality);
}

CodecStream::~CodecStream() = default;

bool CodecStream::isValid() const noexcept
{
    return codec != nullptr && codec->valid;
}

void CodecStream::push (const float* left, const float* right, std::size_t count, Resampler::Stereo& output)
{
    if (! isValid())
        return;
    toCodec.process (left, right, count, encodeInput);
    codec->run (encodeInput, decoded);
    fromCodec.process (decoded[0].data(), decoded[1].data(), decoded[0].size(), output);
    decoded[0].clear();
    decoded[1].clear();
}

float CodecStream::getTruePeak() const noexcept
{
    return codec != nullptr ? codec->peak : 0.0f;
}

void CodecStream::resetPeak() noexcept
{
    if (codec != nullptr)
        codec->peak = 0.0f;
}

std::int64_t CodecStream::getEncodedBytes() const noexcept
{
    return codec != nullptr ? codec->bytes : 0;
}

} // namespace keel
