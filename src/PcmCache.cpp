#include "PcmCache.h"
#include "Mp3Frames.h"
#include "Mp3Reader.h"
#include "RegionAudio.h"

#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace cratesnip
{
namespace
{

class PcmReader final : public juce::AudioFormatReader
{
public:
    PcmReader (std::shared_ptr<const DecodedAudio> pcm, const juce::String& decoderName)
        : AudioFormatReader (nullptr, decoderName), audio (std::move (pcm))
    {
        sampleRate = audio->format.rate;
        numChannels = audio->format.channels;
        lengthInSamples = audio->frames;
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    juce::AudioChannelSet getChannelLayout() override
    {
        const auto layout = juce::AudioChannelSet::fromWaveChannelMask (static_cast<juce::int32> (audio->format.channelMask));
        return layout.size() == static_cast<int> (numChannels) ? layout : AudioFormatReader::getChannelLayout();
    }

    bool readSamples (int* const* destination, int destinationChannels, int offset,
                      juce::int64 start, int count) override
    {
        if (destination == nullptr || start < 0)
            return false;

        const auto channels = static_cast<int> (numChannels);
        const auto frameBytes = static_cast<juce::int64> (numChannels * sizeof (float));
        clearSamplesBeyondAvailableLength (destination, destinationChannels, offset,
                                           juce::jmin (start, lengthInSamples), count, lengthInSamples);
        std::array<float, 8192> interleaved;
        while (count > 0)
        {
            const auto frames = juce::jmin (count, static_cast<int> (interleaved.size()) / channels);
            if (! audio->read (start * frameBytes, interleaved.data(), static_cast<juce::uint32> (frames * frameBytes)))
                return false;

            for (int channel = 0; channel < destinationChannels; ++channel)
                if (auto* output = reinterpret_cast<float*> (destination[channel]))
                    for (int frame = 0; frame < frames; ++frame)
                        output[offset + frame] = channel < channels ? interleaved[static_cast<size_t> (frame * channels + channel)]
                                                                    : 0.0f;
            offset += frames;
            start += frames;
            count -= frames;
        }

        return true;
    }

private:
    std::shared_ptr<const DecodedAudio> audio;
};

std::shared_ptr<DecodedAudio> createPcmCache (juce::AudioFormatReader& reader)
{
    if (! isSupportedChannelCount (reader.numChannels) || ! std::isfinite (reader.sampleRate)
        || reader.sampleRate < 1.0 || reader.sampleRate > std::numeric_limits<juce::uint32>::max())
        return {};

    auto pcm = std::make_shared<DecodedAudio>();
    const auto channelMask = juce::jmax (0, reader.getChannelLayout().getWaveChannelMask());
    pcm->format = { static_cast<juce::uint32> (reader.sampleRate), reader.numChannels, static_cast<juce::uint32> (channelMask) };
    return pcm;
}

bool appendDecodedRange (DecodedAudio& pcm, juce::AudioFormatReader& reader, FrameRange wanted,
                         juce::int64& position, const std::atomic_bool* cancelled)
{
    if (wanted.isEmpty() || wanted.getStart() < position)
        return false;

    // Read contiguously so JUCE never seeks within the decoded audio.
    constexpr int blockFrames = 4096;
    const auto channels = static_cast<int> (reader.numChannels);
    juce::AudioBuffer<float> block (channels, blockFrames);
    std::vector<float> interleaved (static_cast<size_t> (channels) * blockFrames);

    while (position < wanted.getEnd())
    {
        const auto frames = static_cast<int> (juce::jmin (wanted.getEnd() - position,
                                                        static_cast<juce::int64> (blockFrames)));
        if ((cancelled != nullptr && cancelled->load())
            || ! reader.read (block.getArrayOfWritePointers(), channels, position, frames))
            return false;

        const auto skip = static_cast<int> (juce::jlimit (juce::int64 { 0 }, static_cast<juce::int64> (frames),
                                                        wanted.getStart() - position));
        const auto framesToStore = frames - skip;
        position += frames;
        if (framesToStore == 0)
            continue;

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto* samples = block.getReadPointer (channel, skip);
            for (int frame = 0; frame < framesToStore; ++frame)
                interleaved[static_cast<size_t> (frame * channels + channel)] = samples[frame];
        }

        const auto bytes = static_cast<juce::uint32> (framesToStore * channels * sizeof (float));
        if (! pcm.append (interleaved.data(), bytes))
            return false;
        pcm.frames += framesToStore;
    }

    return true;
}

struct SequentialDecode
{
    std::shared_ptr<const DecodedAudio> audio;
    size_t completeRanges = 0;
    juce::String error;
};

// Keeps the ranges before the first one that can't be read. A forward decode can't continue past it.
SequentialDecode decodeAvailableRanges (juce::AudioFormatReader& reader, std::span<const FrameRange> wanted,
                                        const SourceFileAccess& source, const SourceVersion& version,
                                        const std::atomic_bool* cancelled)
{
    auto pcm = createPcmCache (reader);
    if (pcm == nullptr)
        return {};
    if (! pcm->isOpen())
        return { {}, 0, pcm->getWriteError() };

    size_t complete = 0;
    juce::int64 position = 0;
    for (const auto range : wanted)
    {
        const auto framesBefore = pcm->frames;
        if (! appendDecodedRange (*pcm, reader, range, position, cancelled))
        {
            pcm->frames = framesBefore; // Leave out the part of this range that was decoded.
            break;
        }
        ++complete;
    }

    if ((cancelled != nullptr && cancelled->load()) || source.version() != version)
        return {};
    auto error = pcm->getWriteError();
    return { std::move (pcm), complete, std::move (error) };
}

DecodeResult decodeSequentially (juce::AudioFormatReader& reader, FrameRange wanted, const SourceFileAccess& source,
                                 const SourceVersion& version, const std::atomic_bool* cancelled)
{
    auto decoded = decodeAvailableRanges (reader, { &wanted, 1 }, source, version, cancelled);
    if (decoded.completeRanges != 1)
        return { {}, std::move (decoded.error) };
    return { std::move (decoded.audio), {} };
}

} // namespace

CachedReader DecodeCache::open (const SourceVersion& requestedVersion, const juce::String& decoderName, const Decode& decode)
{
    {
        const std::lock_guard lock (mutex);
        if (requestedVersion == version)
            if (auto pcm = audio.lock())
                return { std::make_unique<PcmReader> (std::move (pcm), decoderName), {} };
    }

    auto [pcm, error] = decode();
    if (pcm == nullptr)
        return { {}, std::move (error) };

    {
        const std::lock_guard lock (mutex);
        version = requestedVersion;
        audio = pcm;
    }

    return { std::make_unique<PcmReader> (std::move (pcm), decoderName), {} };
}

CachedReader openWindowsMediaReader (juce::AudioFormat& format, std::unique_ptr<SourceFileAccess> stream,
                                     const SourceVersion& version, const std::atomic_bool* cancelled)
{
    if (stream->version() != version || (cancelled != nullptr && cancelled->load()))
        return {};

    static DecodeCache cache;
    return cache.open (version, format.getFormatName(), [&]() -> DecodeResult
    {
        std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (stream.get(), false));
        if (reader == nullptr)
            return {};
        const auto* source = stream.release(); // The reader now owns the verified stream.
        const FrameRange all { 0, juce::jmax (juce::int64 { 0 }, reader->lengthInSamples) };
        return decodeSequentially (*reader, all, *source, version, cancelled);
    });
}

CachedMp3Audio cacheMp3Audio (juce::AudioFormat& format, juce::AudioFormatReader& reader,
                              SourceFileAccess& source, const SourceVersion& version,
                              std::span<const FrameRange> wanted, const Mp3FrameIndex* index,
                              const std::atomic_bool* cancelled)
{
    if (index != nullptr && index->audio.samples == reader.lengthInSamples && index->audio.sampleRate == reader.sampleRate)
    {
        // The temporary readers share the verified file handle with the whole-file reader.
        const auto filePosition = source.getPosition();
        auto pcm = createPcmCache (reader);
        if (pcm == nullptr)
            return {};
        if (! pcm->isOpen())
            return { {}, 0, pcm->getWriteError() };

        std::optional<PrimedMp3Reader> primed;
        juce::int64 position = 0;
        size_t complete = 0;
        for (const auto range : wanted)
        {
            const auto framesBefore = pcm->frames;
            if (cancelled != nullptr && cancelled->load())
                return {};

            // Adjacent ranges continue the same decode.
            if (! primed || range.getStart() != primed->rawStart + position)
            {
                primed = openPrimedMp3Reader (format, source, *index, range.getStart());
                position = 0;
            }
            if (! primed || primed->reader->numChannels != reader.numChannels
                || primed->reader->sampleRate != reader.sampleRate
                || ! appendDecodedRange (*pcm, *primed->reader, range - primed->rawStart, position, cancelled))
            {
                pcm->frames = framesBefore; // Leave out the part of this range that was decoded.
                break;
            }
            ++complete;
        }

        if (! source.setPosition (filePosition) || source.version() != version)
            return {};

        // Damage gets another try with the continuous decode below. A full drive would only fail again there.
        auto error = pcm->getWriteError();
        if (error.isNotEmpty() && complete == 0)
            return { {}, 0, std::move (error) };
        if (error.isNotEmpty() || complete == wanted.size())
            return { std::make_unique<PcmReader> (std::move (pcm), reader.getFormatName()), complete, std::move (error) };
    }

    auto decoded = decodeAvailableRanges (reader, wanted, source, version, cancelled);
    if (decoded.completeRanges == 0)
        return { {}, 0, std::move (decoded.error) };
    return { std::make_unique<PcmReader> (std::move (decoded.audio), reader.getFormatName()), decoded.completeRanges,
             std::move (decoded.error) };
}

CachedReader openLowRateMp3Reader (juce::AudioFormat& format, SourceFileAccess& stream, juce::int64 firstFrameByteOffset,
                                   const SourceVersion& version, const std::atomic_bool* cancelled)
{
    if (stream.version() != version || (cancelled != nullptr && cancelled->load()))
        return {};

    static DecodeCache cache;
    return cache.open (version, format.getFormatName(), [&]() -> DecodeResult
    {
        const auto frames = countMp3Frames (stream, firstFrameByteOffset, cancelled);
        if (! frames)
            return {};

        auto audio = std::make_unique<juce::SubregionStream> (&stream, frames->bytes.getStart(),
                                                            frames->bytes.getLength(), false);
        std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (audio.get(), false));
        if (reader == nullptr)
            return {};
        audio.release(); // The decoder owns the substream. The verified file stays open here.
        return decodeSequentially (*reader, { 0, frames->samples }, stream, version, cancelled);
    });
}

} // namespace cratesnip
