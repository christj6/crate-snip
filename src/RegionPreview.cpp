#include "RegionPreview.h"
#include "FlacExport.h"
#include "RegionAudio.h"
#include "StereoDownmix.h"
#include "WindowsAudio.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <array>
#include <limits>

namespace cratesnip
{

std::unique_ptr<juce::AudioFormatReaderSource> makePreviewSource (std::unique_ptr<juce::AudioFormatReader> reader,
                                                                  FrameRange region, bool looping)
{
    if (reader == nullptr)
        return {};

    auto layout = reader->getChannelLayout();
    if (hasGuessedWavLayout (*reader))
        layout = juce::AudioChannelSet::discreteChannels (static_cast<int> (reader->numChannels));

   #if JUCE_USE_FLAC
    // JUCE infers a canonical layout. Prefer the same speaker mask used for export.
    if (reader->numChannels > 2 && reader->getFormatName() == juce::FlacAudioFormat().getFormatName())
    {
        layout = juce::AudioChannelSet::discreteChannels (static_cast<int> (reader->numChannels));
        if (auto* input = reader->input)
        {
            const auto position = input->getPosition();
            if (auto speakers = readFlacSurroundLayout (*input, reader->numChannels, nullptr))
                layout = *speakers;
            if (! input->setPosition (position))
                return {};
        }
    }
   #endif
    auto section = downmixToStereo (makeRegionReader (std::move (reader), region), layout);
    if (section == nullptr)
        return {};

    auto preview = std::make_unique<juce::AudioFormatReaderSource> (section.get(), true);
    section.release();
    preview->setLooping (looping);
    return preview;
}

struct PreviewPcmWindow
{
    SourceVersion version;
    FrameRange frames;
    double rate;
    juce::AudioBuffer<float> samples;
};

namespace
{

constexpr juce::int64 maxShortLoopFrames = 4096;
constexpr juce::int64 loopContextFrames = 8192;

class LoopPcmReader final : public juce::AudioFormatReader
{
public:
    LoopPcmReader (std::shared_ptr<const PreviewPcmWindow> window, FrameRange region)
        : AudioFormatReader (nullptr, "MP3 file"), pcm (std::move (window)),
          firstFrame (static_cast<int> (region.getStart() - pcm->frames.getStart()))
    {
        sampleRate = pcm->rate;
        numChannels = static_cast<unsigned> (pcm->samples.getNumChannels());
        lengthInSamples = region.getLength();
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples (int* const* dest, int channels, int offset, juce::int64 start, int count) override
    {
        clearSamplesBeyondAvailableLength (dest, channels, offset, start, count, lengthInSamples);
        if (count <= 0)
            return true;

        for (int channel = 0; channel < channels; ++channel)
            if (dest[channel] != nullptr)
                juce::FloatVectorOperations::copy (reinterpret_cast<float*> (dest[channel]) + offset,
                                                   pcm->samples.getReadPointer (channel, firstFrame + static_cast<int> (start)), count);
        return true;
    }

private:
    const std::shared_ptr<const PreviewPcmWindow> pcm;
    const int firstFrame;
};

VerifiedPreview previewFromLoopCache (std::shared_ptr<const PreviewPcmWindow> cache, FrameRange region)
{
    auto reader = std::make_unique<LoopPcmReader> (cache, region);
    auto preview = std::make_unique<juce::AudioFormatReaderSource> (reader.get(), true);
    reader.release();
    preview->setLooping (true);
    return { std::move (preview), {}, std::move (cache) };
}

} // namespace

BufferedPreview::BufferedPreview (std::unique_ptr<juce::AudioFormatReaderSource> source, juce::TimeSliceThread& readAhead)
    : BufferingAudioSource (source.get(), readAhead, true, 32768),
      readerRate (source->getAudioFormatReader()->sampleRate),
      memoryLoop (dynamic_cast<LoopPcmReader*> (source->getAudioFormatReader()) != nullptr ? source.get() : nullptr)
{
    source.release(); // The buffering source owns the reader source.
}

void BufferedPreview::attachTo (juce::AudioTransportSource& transport)
{
    // The PCM loop can fill a playback block without disk I/O or buffering.
    juce::PositionableAudioSource* input = this;
    if (memoryLoop != nullptr)
        input = memoryLoop;
    transport.setSource (input, 0, nullptr, readerRate);
}

juce::int64 BufferedPreview::getTotalLength() const
{
    const auto length = BufferingAudioSource::getTotalLength();
    if (isLooping())
        return length;

    // JUCE checks the input cursor for EOF. Its resampler reads up to four source frames
    // ahead of playback, including fractional rounding. The reader fills that tail with silence.
    constexpr juce::int64 resamplingLookAhead = 4;
    return length + juce::jmin (resamplingLookAhead, std::numeric_limits<juce::int64>::max() - length);
}

VerifiedPreview openVerifiedPreview (juce::AudioFormatManager& formats, const juce::File& file,
                                     const std::optional<SourceVersion>& expectedVersion, FrameRange region, bool looping,
                                     const std::atomic_bool* cancelled, std::shared_ptr<const PreviewPcmWindow> loopCache)
{
    if (! expectedVersion)
        return { {}, sourceUnavailable };

    auto stream = std::make_unique<SourceFileAccess> (file, SourceFileAccess::Sharing::allowWriters);
    if (stream->version() != expectedVersion)
        return { {}, sourceAccessError (*stream) };

    const auto mp3 = file.hasFileExtension ("mp3");
    const auto shortLoop = mp3 && looping && region.getStart() >= 0 && ! region.isEmpty()
                           && region.getLength() <= maxShortLoopFrames;
    if (cancelled != nullptr && cancelled->load())
        return {};
    if (shortLoop && loopCache != nullptr && loopCache->version == *expectedVersion && loopCache->frames.contains (region))
        return previewFromLoopCache (std::move (loopCache), region);

    const std::array cuts { Region { region, {}, {} } };
    // Use the same frame-aligned decode as export, including the window for short loop edits.
    Mp3ReadWindow decoded { cuts, {}, shortLoop ? loopContextFrames : 0, 0 };
    AudioOpenError failure;
    auto reader = openTrackReader (formats, file, std::move (stream), *expectedVersion, cancelled, &failure,
                                   mp3 ? &decoded : nullptr);
    if (failure.message.isNotEmpty())
        return { {}, std::move (failure.message) };
    if (decoded.failedToDecode (region))
        return { {}, undecodableMp3 };

    const auto cached = decoded.cachedFrames.empty() ? FrameRange() : decoded.cachedFrames.front();
    const auto cachedStart = cached.getStart();
    const auto readerRegion = region - cachedStart;
    if (shortLoop && canReadRegion (reader.get(), readerRegion))
    {
        const auto window = cached.isEmpty() ? padSpan (region, reader->lengthInSamples, loopContextFrames) : cached;
        const auto count = static_cast<int> (window.getLength());
        const auto channels = static_cast<int> (reader->numChannels);
        auto pcm = std::make_shared<PreviewPcmWindow> (PreviewPcmWindow { *expectedVersion, window, reader->sampleRate,
                                                                         juce::AudioBuffer<float> (channels, count) });
        if (reader->read (pcm->samples.getArrayOfWritePointers(), channels, window.getStart() - cachedStart, count))
            return previewFromLoopCache (std::move (pcm), region);

        return { {}, "Could not prepare the MP3 loop." };
    }

    if (auto preview = makePreviewSource (std::move (reader), readerRegion, looping))
        return { std::move (preview), {} };

    return { {}, hasAacCandidateExtension (file) ? "Could not read the selected AAC region." : "Could not read the selected region." };
}

} // namespace cratesnip
