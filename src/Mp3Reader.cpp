#include "Mp3Reader.h"

#include <array>
#include <cstring>
#include <limits>

namespace cratesnip
{

namespace
{

class PrimedMp3Stream final : public juce::InputStream
{
public:
    PrimedMp3Stream (juce::InputStream& input, std::vector<juce::uint8> silentFrame,
                      juce::Range<juce::int64> audioBytes)
        : source (input), prefix (std::move (silentFrame)), audio (audioBytes)
    {
    }

    juce::int64 getTotalLength() override { return static_cast<juce::int64> (prefix.size()) + audio.getLength(); }
    juce::int64 getPosition() override { return position; }
    bool isExhausted() override { return position >= getTotalLength(); }

    bool setPosition (juce::int64 newPosition) override
    {
        if (newPosition < 0 || newPosition > getTotalLength())
            return false;
        position = newPosition;
        return true;
    }

    int read (void* destination, int maxBytes) override
    {
        const auto bytes = static_cast<int> (juce::jmin (static_cast<juce::int64> (maxBytes), getTotalLength() - position));
        if (bytes <= 0)
            return 0;

        const auto prefixSize = static_cast<juce::int64> (prefix.size());
        const auto prefixBytes = static_cast<int> (juce::jlimit (juce::int64 { 0 }, static_cast<juce::int64> (bytes),
                                                                prefixSize - position));
        auto* output = static_cast<juce::uint8*> (destination);
        if (prefixBytes > 0)
        {
            std::memcpy (output, prefix.data() + static_cast<size_t> (position), static_cast<size_t> (prefixBytes));
            position += prefixBytes;
        }

        if (prefixBytes == bytes || ! source.setPosition (audio.getStart() + (position - prefixSize)))
            return prefixBytes;

        const auto fromSource = juce::jmax (0, source.read (output + prefixBytes, bytes - prefixBytes));
        position += fromSource;
        return prefixBytes + fromSource;
    }

private:
    juce::InputStream& source;
    const std::vector<juce::uint8> prefix;
    const juce::Range<juce::int64> audio;
    juce::int64 position = 0;
};

enum class ReservoirFill { complete, tooFewFrames, failed };

ReservoirFill fillMp3Reservoir (juce::InputStream& source, const std::vector<juce::int64>& offsets,
                        size_t frame, juce::uint8* destination, int remaining)
{
    while (remaining > 0 && frame > 0)
    {
        const auto end = offsets[frame];
        const auto start = offsets[--frame];
        const auto header = readMp3Header (source, start);
        if (! header || header->frameBytes != end - start)
            return ReservoirFill::failed;

        // Headers, side information, and CRCs do not contribute to the bit reservoir.
        const auto available = header->frameBytes - header->xingOffset - (header->hasCrc ? 2 : 0);
        if (available <= 0)
            return ReservoirFill::failed;

        const auto copies = juce::jmin (available, remaining);
        destination -= copies;
        if (! source.setPosition (end - copies) || ! readExactly (source, destination, copies))
            return ReservoirFill::failed;
        remaining -= copies;
    }
    return remaining == 0 ? ReservoirFill::complete : ReservoirFill::tooFewFrames;
}

std::optional<PrimedMp3Reader> createPrimedMp3Reader (juce::AudioFormat& format,
                                                       std::unique_ptr<juce::InputStream> input,
                                                       const Mp3Header& header, juce::int64 rawStart,
                                                       juce::int64 totalSamples)
{
    auto reader = std::unique_ptr<juce::AudioFormatReader> (format.createReaderFor (input.get(), false));
    if (reader == nullptr)
        return {};
    input.release();
    if (reader->sampleRate != header.sampleRate || reader->numChannels != (header.mono ? 1u : 2u))
        return {};

    reader->lengthInSamples = totalSamples - rawStart;
    return PrimedMp3Reader { std::move (reader), rawStart };
}

} // namespace

std::optional<PrimedMp3Reader> openPrimedMp3Reader (juce::AudioFormat& format, juce::InputStream& source,
                                                   const Mp3FrameIndex& index, juce::int64 rawCutStart)
{
    constexpr int samplesPerFrame = 1152;
    constexpr int reservoirBytes = 511;
    constexpr int warmupFrames = 4;
    const auto cutFrame = rawCutStart / samplesPerFrame;
    if (rawCutStart < 0 || rawCutStart >= index.audio.samples)
        return {};

    // A cut near zero can use a fresh forward decode of the original stream.
    const auto decodeFromStart = [&]() -> std::optional<PrimedMp3Reader>
    {
        const auto header = readMp3Header (source, index.audio.bytes.getStart());
        if (! header)
            return {};
        // Start at the first audio packet so JUCE never reads an absent Xing count.
        const auto bytes = index.audio.bytes;
        auto input = std::make_unique<juce::SubregionStream> (&source, bytes.getStart(), bytes.getLength(), false);
        return createPrimedMp3Reader (format, std::move (input), *header, 0, index.audio.samples);
    };
    if (cutFrame <= warmupFrames)
        return decodeFromStart();

    // The silent predecessor advances JUCE's synthesis ring once. Pick the same
    // ring phase as a continuous decode and warm up with four genuine frames.
    const auto anchor = 1 + (cutFrame - warmupFrames - 1) / 4 * 4;
    if (static_cast<juce::uint64> (anchor) >= index.offsets.size())
        return {};
    const auto frame = static_cast<size_t> (anchor);
    const auto offset = index.offsets[frame];
    if (! source.setPosition (offset))
        return {};
    const auto rawHeader = static_cast<juce::uint32> (source.readIntBigEndian());

    // Keep version, rate and channels. Use the maximum bitrate with no CRC
    // or padding; zero side information emits silence and loads the payload.
    const auto silentHeader = (rawHeader & ~(0xf000u | 0x0200u)) | 0xe000u | 0x10000u;
    const auto header = parseMp3Header (silentHeader);
    if (! header || header->isLowRate() || header->sampleRate != index.audio.sampleRate
        || header->frameBytes - header->xingOffset < reservoirBytes)
        return {};

    std::vector<juce::uint8> prefix (static_cast<size_t> (header->frameBytes));
    for (size_t i = 0; i < 4; ++i)
        prefix[i] = static_cast<juce::uint8> (silentHeader >> (24u - 8u * i));
    const auto filled = fillMp3Reservoir (source, index.offsets, frame, prefix.data() + prefix.size(), reservoirBytes);
    if (filled == ReservoirFill::tooFewFrames)
        return decodeFromStart(); // Only the first few frames of a low-bitrate file precede the anchor.
    if (filled != ReservoirFill::complete)
        return {};

    const auto audioBytes = juce::Range<juce::int64> (offset, index.audio.bytes.getEnd());
    if (audioBytes.getLength() > std::numeric_limits<juce::int64>::max() - header->frameBytes)
        return {};
    auto input = std::make_unique<PrimedMp3Stream> (source, std::move (prefix), audioBytes);
    const auto rawStart = (anchor - 1) * samplesPerFrame;
    return createPrimedMp3Reader (format, std::move (input), *header, rawStart, index.audio.samples);
}

namespace
{

#if JUCE_USE_MP3AUDIOFORMAT
class RandomAccessMp3Reader final : public juce::AudioFormatReader
{
public:
    RandomAccessMp3Reader (std::unique_ptr<juce::InputStream> source, std::shared_ptr<const Mp3FrameIndex> frames,
                           unsigned channels)
        : AudioFormatReader (nullptr, juce::MP3AudioFormat().getFormatName()),
          file (std::move (source)), index (std::move (frames))
    {
        sampleRate = index->audio.sampleRate;
        numChannels = channels;
        lengthInSamples = index->audio.samples;
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples (int* const* destination, int destinationChannels, int offset,
                      juce::int64 start, int count) override
    {
        clearSamplesBeyondAvailableLength (destination, destinationChannels, offset, start, count, lengthInSamples);
        if (count <= 0)
            return true;

        if ((decoder == nullptr || start != position) && ! startAt (start))
            return false;

        // Keep the decoder's positions sequential so JUCE never seeks.
        if (! decoder->readSamples (destination, destinationChannels, offset, start - decoderStart, count))
        {
            decoder.reset();
            return false;
        }
        position = start + count;
        return true;
    }

    using juce::AudioFormatReader::readMaxLevels;

    void readMaxLevels (juce::int64 start, juce::int64 count, juce::Range<float>* levels, int channels) override
    {
        if (count != 1 || start < 0 || start >= lengthInSamples || channels < 1 || channels > static_cast<int> (numChannels))
            return AudioFormatReader::readMaxLevels (start, count, levels, channels);

        // Several pixels can cover the same sample at high zoom. Keep the decoder moving forward.
        if (start != cachedFrame)
        {
            float* outputs[] { &cachedSample[0], &cachedSample[1] };
            cachedFrame = -1;
            if (! read (outputs, static_cast<int> (numChannels), start, 1))
            {
                for (int i = 0; i < channels; ++i)
                    levels[i] = {};
                return;
            }
            cachedFrame = start;
        }

        for (int i = 0; i < channels; ++i)
        {
            const auto value = cachedSample[static_cast<size_t> (i)];
            levels[i] = { value, value };
        }
    }

private:
    juce::int64 cachedFrame = -1;
    std::array<float, 2> cachedSample {};

    bool startAt (juce::int64 start)
    {
        decoder.reset();
        auto primed = openPrimedMp3Reader (format, *file, *index, start);
        if (! primed || primed->rawStart > start)
            return false;

        decoder = std::move (primed->reader);
        decoderStart = position = primed->rawStart;

        // Decode the preroll from the decoder's position zero and discard it.
        juce::AudioBuffer<float> scratch (static_cast<int> (numChannels), 4096);
        while (position < start)
        {
            const auto count = static_cast<int> (juce::jmin (start - position, static_cast<juce::int64> (scratch.getNumSamples())));
            if (! decoder->readSamples (reinterpret_cast<int* const*> (scratch.getArrayOfWritePointers()),
                                        static_cast<int> (numChannels), 0, position - decoderStart, count))
            {
                decoder.reset();
                return false;
            }
            position += count;
        }
        return true;
    }

    juce::MP3AudioFormat format;
    std::unique_ptr<juce::InputStream> file;
    const std::shared_ptr<const Mp3FrameIndex> index;
    std::unique_ptr<juce::AudioFormatReader> decoder;
    juce::int64 decoderStart = 0; // Raw position of the decoder's first sample.
    juce::int64 position = 0;     // Raw position the decoder delivers next.
};
#endif

} // namespace

std::unique_ptr<juce::AudioFormatReader> openRandomAccessMp3Reader (std::unique_ptr<juce::InputStream>& source,
                                                                   std::shared_ptr<const Mp3FrameIndex> index)
{
   #if JUCE_USE_MP3AUDIOFORMAT
    if (source == nullptr || index == nullptr || index->offsets.empty() || index->audio.samples <= 0)
        return {};
    const auto header = readMp3Header (*source, index->offsets.front());
    if (! header || header->isLowRate() || header->sampleRate != index->audio.sampleRate)
        return {};
    return std::make_unique<RandomAccessMp3Reader> (std::move (source), std::move (index), header->mono ? 1u : 2u);
   #else
    juce::ignoreUnused (source, index);
    return {};
   #endif
}

} // namespace cratesnip
