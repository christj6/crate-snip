#include "FlacExport.h"

#if JUCE_USE_FLAC

// Use the same statically linked libFLAC as JUCE's FLAC reader.
#define FLAC__NO_DLL 1
#include <juce_audio_formats/codecs/flac/stream_decoder.h>

#include <array>
#include <bit>
#include <charconv>
#include <climits>
#include <cstdint>
#include <string_view>

namespace cratesnip
{
namespace
{

constexpr auto missingAudio = "Could not read the selected FLAC audio. The source may be incomplete or damaged.";

struct DeleteDecoder
{
    void operator() (FLAC__StreamDecoder* decoder) const { FLAC__stream_decoder_delete (decoder); }
};

class FlacExport
{
public:
    FlacExport (juce::InputStream& input, const std::atomic_bool* cancel)
        : source (input), cancelled (cancel), inputLength (source.getTotalLength())
    {
    }

    std::optional<juce::AudioChannelSet> readSurroundLayout (unsigned int channels)
    {
        // FLAC's default samples for three to eight channels are already in ascending WAV mask order.
        constexpr std::array defaultMasks { 0x007u, 0x033u, 0x037u, 0x03fu, 0x70fu, 0x63fu };
        if (channels < 3 || channels > 8)
            return {};
        waveMask = defaultMasks[channels - 3];
        if (! readHeaders (readChannelMask))
            return {};

        constexpr auto waveSpeakerBits = (1u << juce::AudioChannelSet::topRearRight) - 1;
        if ((waveMask & ~waveSpeakerBits) != 0)
            return {};

        auto layout = juce::AudioChannelSet::fromWaveChannelMask (static_cast<int> (waveMask));
        if (layout.size() != static_cast<int> (channels))
            return {};

        return layout;
    }

    juce::String run (FrameRange region, juce::AudioFormatWriter& output)
    {
        if (isCancelled())
            return "Export cancelled.";

        auto decoder = readHeaders (nullptr);
        if (decoder == nullptr)
            return isCancelled() ? "Export cancelled." : missingAudio;

        writer = &output;
        nextFrame = static_cast<FLAC__uint64> (region.getStart());
        endFrame = static_cast<FLAC__uint64> (region.getEnd());
        samples.emplace (writer->getNumChannels(), blockSize);

        // An exact seek delivers the first (possibly partial) frame through writeFrame.
        bool ok = nextFrame == 0 || FLAC__stream_decoder_seek_absolute (decoder.get(), nextFrame);
        while (ok && ! decodeFailed && ! isCancelled() && nextFrame < endFrame)
        {
            const auto before = nextFrame;
            ok = FLAC__stream_decoder_process_single (decoder.get()) && nextFrame > before;
        }

        if (isCancelled())
            return "Export cancelled.";
        if (writeFailed)
            return "Could not finish writing the WAV.";
        if (! ok || decodeFailed || nextFrame != endFrame)
            return missingAudio;

        return {};
    }

private:
    std::unique_ptr<FLAC__StreamDecoder, DeleteDecoder> readHeaders (FLAC__StreamDecoderMetadataCallback metadata)
    {
        std::unique_ptr<FLAC__StreamDecoder, DeleteDecoder> decoder (FLAC__stream_decoder_new());
        if (decoder == nullptr || inputLength <= 0 || ! source.setPosition (0))
            return {};

        if (metadata != nullptr
            && ! FLAC__stream_decoder_set_metadata_respond (decoder.get(), FLAC__METADATA_TYPE_VORBIS_COMMENT))
            return {};

        if (FLAC__stream_decoder_init_stream (decoder.get(), readBytes, seek, tell, length, eof,
                                              writeFrame, metadata, decodeError, this) != FLAC__STREAM_DECODER_INIT_STATUS_OK)
            return {};

        if (! FLAC__stream_decoder_process_until_end_of_metadata (decoder.get()) || decodeFailed)
            return {};

        return decoder;
    }

    static void readChannelMask (const FLAC__StreamDecoder*, const FLAC__StreamMetadata* metadata, void* client)
    {
        if (metadata->type != FLAC__METADATA_TYPE_VORBIS_COMMENT)
            return;

        constexpr std::string_view prefix = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=";
        const auto& comments = metadata->data.vorbis_comment;
        for (unsigned int index = 0; index < comments.num_comments; ++index)
        {
            const auto& entry = comments.comments[index];
            const std::string_view comment (reinterpret_cast<const char*> (entry.entry), entry.length);
            if (comment.size() < prefix.size()
                || juce::CharPointer_ASCII (comment.data()).compareIgnoreCaseUpTo (juce::CharPointer_ASCII (prefix.data()),
                                                                                 static_cast<int> (prefix.size())) != 0)
                continue;

            const auto value = comment.substr (prefix.size());
            auto& self = context (client);
            if (! value.starts_with ("0x") && ! value.starts_with ("0X"))
            {
                self.decodeFailed = true;
                return;
            }

            const auto end = value.data() + value.size();
            const auto [position, error] = std::from_chars (value.data() + 2, end, self.waveMask, 16);
            if (error != std::errc() || position != end)
                self.decodeFailed = true;
            return;
        }
    }

    bool isCancelled() const { return cancelled != nullptr && cancelled->load(); }

    static FlacExport& context (void* client) { return *static_cast<FlacExport*> (client); }

    static FLAC__StreamDecoderReadStatus readBytes (const FLAC__StreamDecoder*, FLAC__byte* data,
                                                    size_t* bytes, void* client)
    {
        auto& self = context (client);
        if (*bytes == 0 || self.isCancelled())
            return FLAC__STREAM_DECODER_READ_STATUS_ABORT;

        const auto count = self.source.read (data, static_cast<int> (juce::jmin (*bytes, static_cast<size_t> (INT_MAX))));
        *bytes = static_cast<size_t> (juce::jmax (0, count));
        if (count > 0)
            return FLAC__STREAM_DECODER_READ_STATUS_CONTINUE;

        return self.source.getPosition() >= self.inputLength ? FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM
                                                            : FLAC__STREAM_DECODER_READ_STATUS_ABORT;
    }

    static FLAC__StreamDecoderSeekStatus seek (const FLAC__StreamDecoder*, FLAC__uint64 offset, void* client)
    {
        auto& self = context (client);
        return offset <= static_cast<FLAC__uint64> (self.inputLength)
            && self.source.setPosition (static_cast<juce::int64> (offset)) ? FLAC__STREAM_DECODER_SEEK_STATUS_OK
                                                                         : FLAC__STREAM_DECODER_SEEK_STATUS_ERROR;
    }

    static FLAC__StreamDecoderTellStatus tell (const FLAC__StreamDecoder*, FLAC__uint64* offset, void* client)
    {
        *offset = static_cast<FLAC__uint64> (context (client).source.getPosition());
        return FLAC__STREAM_DECODER_TELL_STATUS_OK;
    }

    static FLAC__StreamDecoderLengthStatus length (const FLAC__StreamDecoder*, FLAC__uint64* bytes, void* client)
    {
        *bytes = static_cast<FLAC__uint64> (context (client).inputLength);
        return FLAC__STREAM_DECODER_LENGTH_STATUS_OK;
    }

    static FLAC__bool eof (const FLAC__StreamDecoder*, void* client)
    {
        auto& self = context (client);
        return self.source.getPosition() >= self.inputLength;
    }

    static void decodeError (const FLAC__StreamDecoder*, FLAC__StreamDecoderErrorStatus, void* client)
    {
        // libFLAC can continue after a damaged frame and fill gaps with silence.
        context (client).decodeFailed = true;
    }

    static FLAC__StreamDecoderWriteStatus writeFrame (const FLAC__StreamDecoder*, const FLAC__Frame* frame,
                                                      const FLAC__int32* const* data, void* client)
    {
        auto& self = context (client);
        return self.writeSamples (frame->header, data) ? FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE
                                                     : FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    }

    bool writeSamples (const FLAC__FrameHeader& header, const FLAC__int32* const* data)
    {
        if (writer == nullptr || decodeFailed || header.number_type != FLAC__FRAME_NUMBER_TYPE_SAMPLE_NUMBER
            || header.number.sample_number != nextFrame
            || header.channels != static_cast<unsigned int> (writer->getNumChannels())
            || header.sample_rate != writer->getSampleRate() || header.bits_per_sample == 0 || header.bits_per_sample > 32)
            return false;

        const auto frames = static_cast<int> (juce::jmin (endFrame - nextFrame, static_cast<FLAC__uint64> (header.blocksize)));
        const auto shift = 32 - header.bits_per_sample;
        for (int offset = 0; offset < frames;)
        {
            if (isCancelled())
                return false;

            const auto count = juce::jmin (blockSize, frames - offset);
            std::array<const int*, FLAC__MAX_CHANNELS + 1> channels {};
            for (int channel = 0; channel < samples->getNumChannels(); ++channel)
            {
                auto* destination = samples->getWritePointer (channel);
                for (int sample = 0; sample < count; ++sample)
                {
                    const auto value = static_cast<std::uint32_t> (data[channel][offset + sample]);
                    destination[sample] = std::bit_cast<int> (value << shift);
                }
                channels[static_cast<size_t> (channel)] = destination;
            }

            if (! writer->write (channels.data(), count))
            {
                writeFailed = true;
                return false;
            }

            offset += count;
            nextFrame += static_cast<FLAC__uint64> (count);
        }

        return true;
    }

    static constexpr int blockSize = 4096;
    juce::InputStream& source;
    const std::atomic_bool* cancelled;
    const juce::int64 inputLength;
    juce::AudioFormatWriter* writer = nullptr;
    FLAC__uint64 nextFrame = 0;
    FLAC__uint64 endFrame = 0;
    std::uint32_t waveMask = 0;
    std::optional<juce::AudioBuffer<int>> samples;
    bool decodeFailed = false;
    bool writeFailed = false;
};

} // namespace

std::optional<juce::AudioChannelSet> readFlacSurroundLayout (juce::InputStream& source, unsigned int channels,
                                                            const std::atomic_bool* cancelled)
{
    return FlacExport (source, cancelled).readSurroundLayout (channels);
}

juce::String writeFlacRegion (juce::InputStream& source, FrameRange region, juce::AudioFormatWriter& writer,
                             const std::atomic_bool* cancelled)
{
    return FlacExport (source, cancelled).run (region, writer);
}

} // namespace cratesnip

#endif
