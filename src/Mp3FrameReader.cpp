#include "Mp3FrameReader.h"

#include <array>
#include <cstring>

namespace cratesnip
{
namespace
{

#if JUCE_USE_MP3AUDIOFORMAT

constexpr int synthesisPhaseFrames = 4; // Each frame advances the decoder's 16-slot window by 36 slots.
constexpr int maxMainDataBegin = 511;

int sideInfoBytes (unsigned numChannels) { return numChannels == 1 ? 17 : 32; }

// Presents synthetic frames followed by part of the source, without copying the source.
class SplicedStream final : public juce::InputStream
{
public:
    SplicedStream (juce::MemoryBlock leadIn, juce::InputStream& source, juce::Range<juce::int64> bytes)
        : prefix (std::move (leadIn)), file (source), fileBytes (bytes)
    {
    }

    juce::int64 getTotalLength() override { return prefixLength() + fileBytes.getLength(); }
    juce::int64 getPosition() override { return position; }
    bool isExhausted() override { return position >= getTotalLength(); }

    bool setPosition (juce::int64 newPosition) override
    {
        position = juce::jlimit (juce::int64 { 0 }, getTotalLength(), newPosition);
        return true;
    }

    int read (void* destination, int bytes) override
    {
        auto* output = static_cast<char*> (destination);
        int done = 0;
        while (done < bytes && position < getTotalLength())
        {
            const auto wanted = static_cast<juce::int64> (bytes - done);
            if (position < prefixLength())
            {
                const auto count = static_cast<int> (juce::jmin (wanted, prefixLength() - position));
                std::memcpy (output + done, static_cast<const char*> (prefix.getData()) + position, static_cast<size_t> (count));
                done += count;
                position += count;
                continue;
            }

            const auto offset = fileBytes.getStart() + position - prefixLength();
            const auto count = static_cast<int> (juce::jmin (wanted, fileBytes.getEnd() - offset));
            const auto read = file.setPosition (offset) ? file.read (output + done, count) : 0;
            if (read <= 0)
                break;
            done += read;
            position += read;
        }
        return done;
    }

private:
    juce::int64 prefixLength() const { return static_cast<juce::int64> (prefix.getSize()); }

    const juce::MemoryBlock prefix;
    juce::InputStream& file;
    const juce::Range<juce::int64> fileBytes;
    juce::int64 position = 0;
};

class Mp3FrameReader final : public juce::AudioFormatReader
{
public:
    Mp3FrameReader (std::unique_ptr<juce::InputStream> source, std::shared_ptr<const Mp3FrameIndex> frames)
        : AudioFormatReader (nullptr, juce::MP3AudioFormat().getFormatName()),
          file (std::move (source)), index (std::move (frames))
    {
        sampleRate = index->sampleRate;
        numChannels = index->numChannels;
        lengthInSamples = index->numSamples();
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples (int* const* destination, int destinationChannels, int offset,
                      juce::int64 start, int count) override
    {
        clearSamplesBeyondAvailableLength (destination, destinationChannels, offset, start, count, lengthInSamples);
        if (count <= 0)
            return true;

        if ((decoder == nullptr || start != position) && ! startDecoderAt (start))
            return false;

        // Positions stay sequential for the decoder, so JUCE never seeks.
        if (! decoder->readSamples (destination, destinationChannels, offset, start - decoderStart, count))
        {
            decoder.reset();
            return false;
        }

        position = start + count;
        return true;
    }

private:
    bool startDecoderAt (juce::int64 start)
    {
        decoder.reset();
        const auto frames = static_cast<int> (index->numFrames());
        const auto target = static_cast<int> (start / Mp3FrameIndex::samplesPerFrame);
        if (start < 0 || target >= frames)
            return false;

        // One frame of warm-up settles the overlap-add and synthesis history.
        const auto first = juce::jmax (0, target - 1);
        const auto leadInFrames = first == 0 ? 0 : (first - 1) % synthesisPhaseFrames + 1;
        auto leadIn = makeLeadIn (first, leadInFrames);
        if (leadInFrames > 0 && leadIn.isEmpty())
            return false;

        const juce::Range<juce::int64> bytes { index->offsets[static_cast<size_t> (first)], index->offsets.back() };
        auto* spliced = new SplicedStream (std::move (leadIn), *file, bytes);
        decoder.reset (juce::MP3AudioFormat().createReaderFor (spliced, true));
        if (decoder == nullptr || ! juce::exactlyEqual (decoder->sampleRate, sampleRate) || decoder->numChannels != numChannels)
        {
            decoder.reset();
            return false;
        }

        decoderStart = static_cast<juce::int64> (first - leadInFrames) * Mp3FrameIndex::samplesPerFrame;
        position = decoderStart;
        return skipTo (start);
    }

    // Decodes and discards samples up to start, reading from the decoder's position zero.
    bool skipTo (juce::int64 start)
    {
        juce::AudioBuffer<float> scratch (static_cast<int> (numChannels), Mp3FrameIndex::samplesPerFrame);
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

    // Silent frames with no side-information data. The last one carries the main data that precedes
    // the first real frame, which that frame can reach back into through main_data_begin.
    juce::MemoryBlock makeLeadIn (int firstFrame, int count)
    {
        if (count == 0)
            return {};

        constexpr juce::uint32 keepFields = 0xfffe0cc0u; // Sync, version, layer, sample rate and channel mode.
        constexpr juce::uint32 noCrc = 0x00010000u;
        constexpr juce::uint32 bitrate320 = 14u << 12;
        const auto header = (index->firstHeader & keepFields) | noCrc | bitrate320;
        const auto frameBytes = 144000 * 320 / index->sampleRate;
        const auto side = sideInfoBytes (numChannels);

        juce::MemoryBlock leadIn (static_cast<size_t> (frameBytes * count), true);
        auto* bytes = static_cast<juce::uint8*> (leadIn.getData());
        for (int frame = 0; frame < count; ++frame)
            for (int i = 0; i < 4; ++i)
                bytes[frame * frameBytes + i] = static_cast<juce::uint8> (header >> (24 - 8 * i));

        // Fill the last frame's main data from the end backwards with the preceding frames' main data.
        auto* reservoirEnd = bytes + leadIn.getSize();
        const auto capacity = frameBytes - 4 - side;
        int filled = 0;
        for (auto frame = firstFrame - 1; frame >= 0 && filled < juce::jmin (capacity, maxMainDataBegin); --frame)
        {
            const auto frameStart = index->offsets[static_cast<size_t> (frame)];
            const auto frameEnd = index->offsets[static_cast<size_t> (frame) + 1];
            std::array<juce::uint8, 4> word {};
            if (! file->setPosition (frameStart) || file->read (word.data(), 4) != 4)
                return {};

            const auto hasCrc = (word[1] & 1) == 0;
            const auto mainData = frameStart + 4 + (hasCrc ? 2 : 0) + side;
            const auto take = static_cast<int> (juce::jmin (frameEnd - mainData, static_cast<juce::int64> (capacity - filled)));
            if (take < 0 || ! file->setPosition (frameEnd - take)
                || file->read (reservoirEnd - filled - take, take) != take)
                return {};
            filled += take;
        }
        return leadIn;
    }

    std::unique_ptr<juce::InputStream> file;
    const std::shared_ptr<const Mp3FrameIndex> index;
    std::unique_ptr<juce::AudioFormatReader> decoder;
    juce::int64 decoderStart = 0; // Raw sample position of the decoder's first output sample.
    juce::int64 position = 0;     // Raw sample position the decoder delivers next.
};

#endif

} // namespace

std::unique_ptr<juce::AudioFormatReader> makeMp3FrameReader (std::unique_ptr<juce::InputStream> source,
                                                            std::shared_ptr<const Mp3FrameIndex> index)
{
   #if JUCE_USE_MP3AUDIOFORMAT
    if (source == nullptr || index == nullptr || index->numFrames() <= 0 || index->sampleRate <= 0
        || (index->numChannels != 1 && index->numChannels != 2))
        return {};
    return std::make_unique<Mp3FrameReader> (std::move (source), std::move (index));
   #else
    juce::ignoreUnused (source, index);
    return {};
   #endif
}

} // namespace cratesnip
