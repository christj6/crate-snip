#include "RegionPreview.h"
#include "FlacExport.h"
#include "Mp3Track.h"
#include "RegionAudio.h"
#include "StereoDownmix.h"
#include "WindowsAudio.h"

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

BufferedPreview::BufferedPreview (std::unique_ptr<juce::AudioFormatReaderSource> input, juce::TimeSliceThread& thread)
    : source (std::move (input)), readAhead (thread),
      readerRate (source->getAudioFormatReader()->sampleRate),
      isMemoryLoop (dynamic_cast<LoopPcmReader*> (source->getAudioFormatReader()) != nullptr)
{
    if (! isMemoryLoop)
        readAhead.addTimeSliceClient (this);
}

BufferedPreview::~BufferedPreview()
{
    readAhead.removeTimeSliceClient (this);
}

bool BufferedPreview::waitUntilReady (const std::atomic_bool* cancelled)
{
    const auto framesNeeded = juce::jmin (static_cast<juce::int64> (readerRate / 4), static_cast<juce::int64> (capacity / 2));
    while (cancelled == nullptr || ! cancelled->load())
    {
        {
            const juce::ScopedLock sl (lock);
            if (isMemoryLoop || bufferedEnd - position >= framesNeeded)
                return true;
        }
        chunkAdded.wait (20);
    }
    return false;
}

void BufferedPreview::attachTo (juce::AudioTransportSource& transport)
{
    // The PCM loop can fill a playback block without disk I/O or buffering.
    juce::PositionableAudioSource* input = this;
    if (isMemoryLoop)
        input = source.get();
    transport.setSource (input, 0, nullptr, readerRate);
}

void BufferedPreview::readChunk (juce::int64 start)
{
    // juce::AudioFormatReaderSource ignores failed reads, which can leave old or partly decoded audio behind.
    auto& reader = *source->getAudioFormatReader();
    chunk.clear();
    for (int offset = 0; offset < chunkFrames;)
    {
        const auto frame = isLooping() ? (start + offset) % reader.lengthInSamples : start + offset;
        const auto frames = static_cast<int> (juce::jmin (static_cast<juce::int64> (chunkFrames - offset), reader.lengthInSamples - frame));
        if (frames <= 0)
            return; // Past the end of a one-shot preview.
        if (! reader.read (&chunk, offset, frames, frame, true, true))
            chunk.clear (offset, frames);
        offset += frames;
    }
}

int BufferedPreview::useTimeSlice()
{
    constexpr int msUntilNextCheck = 20;
    juce::int64 start;
    {
        const juce::ScopedLock sl (lock);
        if (bufferedEnd - position > capacity - chunkFrames)
            return msUntilNextCheck;
        start = bufferedEnd;
    }

    readChunk (start);

    {
        const juce::ScopedLock sl (lock);
        if (bufferedEnd != start)
            return 0; // The position moved during the read.

        const auto offset = static_cast<int> (start % capacity);
        const auto beforeWrap = juce::jmin (chunkFrames, capacity - offset);
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        {
            buffer.copyFrom (channel, offset, chunk, channel, 0, beforeWrap);
            buffer.copyFrom (channel, 0, chunk, channel, beforeWrap, chunkFrames - beforeWrap);
        }
        bufferedEnd += chunkFrames;
    }
    chunkAdded.signal();
    return 0;
}

void BufferedPreview::getNextAudioBlock (const juce::AudioSourceChannelInfo& info)
{
    info.clearActiveBufferRegion();

    // If the file can't keep up, play silence and resume from the same frame.
    const juce::ScopedLock sl (lock);
    const auto frames = static_cast<int> (juce::jmin (static_cast<juce::int64> (info.numSamples), bufferedEnd - position));
    const auto offset = static_cast<int> (position % capacity);
    const auto beforeWrap = juce::jmin (frames, capacity - offset);
    for (int channel = 0; channel < juce::jmin (buffer.getNumChannels(), info.buffer->getNumChannels()); ++channel)
    {
        info.buffer->copyFrom (channel, info.startSample, buffer, channel, offset, beforeWrap);
        info.buffer->copyFrom (channel, info.startSample + beforeWrap, buffer, channel, 0, frames - beforeWrap);
    }
    position += frames;
}

void BufferedPreview::setNextReadPosition (juce::int64 newPosition)
{
    {
        const juce::ScopedLock sl (lock);
        if (newPosition < position || newPosition > bufferedEnd)
            bufferedEnd = newPosition;
        position = newPosition;
    }
    readAhead.moveToFrontOfQueue (this);
}

juce::int64 BufferedPreview::getNextReadPosition() const
{
    const juce::ScopedLock sl (lock);
    return isLooping() ? position % source->getTotalLength() : position;
}

juce::int64 BufferedPreview::getTotalLength() const
{
    const auto length = source->getTotalLength();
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
    AudioOpenError failure;
    auto decoded = openTrackCuts (formats, file, std::move (stream), *expectedVersion,
                                  { cuts, shortLoop ? loopContextFrames : 0 }, cancelled, &failure);
    auto& reader = decoded.reader;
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
