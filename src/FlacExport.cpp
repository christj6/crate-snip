#include "FlacExport.h"

#if JUCE_USE_FLAC

// Use the same statically linked libFLAC as JUCE's FLAC reader.
#define FLAC__NO_DLL 1
#include <juce_audio_formats/codecs/flac/stream_decoder.h>

#include <array>
#include <bit>
#include <climits>
#include <cstdint>

namespace cratesnip
{
namespace
{

constexpr auto missingAudio = "Could not read the selected FLAC audio. The source may be incomplete or damaged.";

class FlacExport
{
public:
    FlacExport (juce::InputStream& input, FrameRange region, juce::AudioFormatWriter& output,
                const std::atomic_bool* cancel)
        : source (input), writer (output), cancelled (cancel), inputLength (source.getTotalLength()),
          nextFrame (static_cast<FLAC__uint64> (region.getStart())),
          endFrame (static_cast<FLAC__uint64> (region.getEnd())),
          samples (static_cast<int> (writer.getNumChannels()), blockSize)
    {
    }

    juce::String run()
    {
        if (isCancelled())
            return "Export cancelled.";

        std::unique_ptr<FLAC__StreamDecoder, decltype (&FLAC__stream_decoder_delete)>
            decoder (FLAC__stream_decoder_new(), FLAC__stream_decoder_delete);
        if (decoder == nullptr || inputLength <= 0 || ! source.setPosition (0))
            return missingAudio;

        if (FLAC__stream_decoder_init_stream (decoder.get(), readBytes, seek, tell, length, eof,
                                              writeFrame, nullptr, decodeError, this) != FLAC__STREAM_DECODER_INIT_STATUS_OK)
            return missingAudio;

        if (! FLAC__stream_decoder_process_until_end_of_metadata (decoder.get()) || decodeFailed)
            return isCancelled() ? "Export cancelled." : missingAudio;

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
        if (decodeFailed || header.number_type != FLAC__FRAME_NUMBER_TYPE_SAMPLE_NUMBER
            || header.number.sample_number != nextFrame
            || header.channels != static_cast<unsigned int> (writer.getNumChannels())
            || header.sample_rate != writer.getSampleRate() || header.bits_per_sample == 0 || header.bits_per_sample > 32)
            return false;

        const auto frames = static_cast<int> (juce::jmin (endFrame - nextFrame, static_cast<FLAC__uint64> (header.blocksize)));
        const auto shift = 32 - header.bits_per_sample;
        for (int offset = 0; offset < frames;)
        {
            if (isCancelled())
                return false;

            const auto count = juce::jmin (blockSize, frames - offset);
            std::array<const int*, FLAC__MAX_CHANNELS + 1> channels {};
            for (int channel = 0; channel < samples.getNumChannels(); ++channel)
            {
                auto* destination = samples.getWritePointer (channel);
                for (int sample = 0; sample < count; ++sample)
                {
                    const auto value = static_cast<std::uint32_t> (data[channel][offset + sample]);
                    destination[sample] = std::bit_cast<int> (value << shift);
                }
                channels[static_cast<size_t> (channel)] = destination;
            }

            if (! writer.write (channels.data(), count))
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
    juce::AudioFormatWriter& writer;
    const std::atomic_bool* cancelled;
    const juce::int64 inputLength;
    FLAC__uint64 nextFrame;
    const FLAC__uint64 endFrame;
    juce::AudioBuffer<int> samples;
    bool decodeFailed = false;
    bool writeFailed = false;
};

} // namespace

juce::String writeFlacRegion (juce::InputStream& source, FrameRange region, juce::AudioFormatWriter& writer,
                             const std::atomic_bool* cancelled)
{
    return FlacExport (source, region, writer, cancelled).run();
}

} // namespace cratesnip

#endif
