#include "RegionAudio.h"
#include "AiffAudio.h"
#include "Gapless.h"
#include "Mp3Frames.h"
#include "Mp3Reader.h"
#include "PcmCache.h"
#include "SurroundChannels.h"
#include "WindowsAudio.h"

#include <algorithm>
#include <mutex>

namespace cratesnip
{

bool canReadRegion (const juce::AudioFormatReader* reader, FrameRange region)
{
    return reader != nullptr && isSupportedChannelCount (reader->numChannels)
           && aiffDecodingError (*reader).isEmpty() && ! region.isEmpty()
           && region.getStart() >= 0 && region.getEnd() <= reader->lengthInSamples;
}

std::unique_ptr<juce::AudioFormatReader> makeRegionReader (std::unique_ptr<juce::AudioFormatReader> reader,
                                                         FrameRange region)
{
    if (! canReadRegion (reader.get(), region))
        return {};

    auto section = std::make_unique<juce::AudioSubsectionReader> (reader.get(), region.getStart(),
                                                                region.getLength(), true);
    reader.release();
    return section;
}

bool hasGuessedWavLayout (const juce::AudioFormatReader& reader)
{
    return (reader.numChannels == 7 || reader.numChannels == 8)
           && reader.getFormatName() == juce::WavAudioFormat().getFormatName()
           && reader.metadataValues.getValue ("ChannelMask", {}).isEmpty();
}

FrameRange padSpan (FrameRange span, juce::int64 length, juce::int64 padding)
{
    return { span.getStart() - juce::jmin (padding, span.getStart()),
             span.getEnd() + juce::jmin (padding, length - span.getEnd()) };
}

namespace
{

#if JUCE_USE_MP3AUDIOFORMAT
std::vector<FrameRange> joinTouchingSpans (std::span<const FrameRange> ordered)
{
    std::vector<FrameRange> joined;
    for (const auto span : ordered)
    {
        if (! joined.empty() && span.getStart() <= joined.back().getEnd())
            joined.back() = joined.back().getUnionWith (span);
        else
            joined.push_back (span);
    }
    return joined;
}

// The parts of the track to decode, in order and without overlap. They're split wherever a cut starts or
// ends, so damage inside one cut leaves the audio of its neighbours complete.
std::vector<FrameRange> requestedSpans (const Mp3ReadWindow& request)
{
    const FrameRange available { 0, request.trackFrames };
    std::vector<FrameRange> spans;
    std::vector<juce::int64> edges;
    for (const auto& cut : request.cuts)
    {
        if (cut.frames.isEmpty() || ! available.contains (cut.frames))
            continue;
        spans.push_back (padSpan (cut.frames, request.trackFrames, request.padding));
        edges.push_back (cut.frames.getStart());
        edges.push_back (cut.frames.getEnd());
    }

    std::sort (spans.begin(), spans.end(), [] (FrameRange a, FrameRange b) { return a.getStart() < b.getStart(); });
    std::sort (edges.begin(), edges.end());

    std::vector<FrameRange> parts;
    auto edge = edges.cbegin();
    for (const auto span : joinTouchingSpans (spans))
    {
        auto start = span.getStart();
        for (; edge != edges.cend() && *edge <= span.getEnd(); ++edge)
        {
            if (*edge > start)
            {
                parts.push_back ({ start, *edge });
                start = *edge;
            }
        }
        if (start < span.getEnd())
            parts.push_back ({ start, span.getEnd() });
    }
    return parts;
}

struct Mp3Scan
{
    std::shared_ptr<const Mp3FrameIndex> index;
    std::optional<Mp3FrameCount> frames; // Empty when the native reader's length applies.
    std::optional<juce::int64> truncatedAt;
};

Mp3Scan cachedMp3Scan (SourceFileAccess& source, juce::int64 firstFrameByteOffset,
                       const SourceVersion& version, const std::atomic_bool* cancelled)
{
    // One editor process handles one track. The cache owns offsets only, never a file handle.
    static std::mutex mutex;
    static std::optional<SourceVersion> cachedVersion;
    static Mp3Scan cachedScan;
    {
        const std::lock_guard lock (mutex);
        if (cachedVersion == version)
            return cachedScan;
    }

    Mp3Scan scan;
    if (auto index = indexStandardMp3Frames (source, firstFrameByteOffset, cancelled, &scan.truncatedAt))
    {
        scan.frames = index->audio;
        scan.index = std::make_shared<const Mp3FrameIndex> (std::move (*index));
    }
    else
    {
        scan.frames = countMp3Frames (source, firstFrameByteOffset, cancelled);
    }
    if (cancelled != nullptr && cancelled->load())
        return {};

    if (source.version() == version)
    {
        const std::lock_guard lock (mutex);
        cachedVersion = version;
        cachedScan = scan;
    }
    return scan;
}

std::unique_ptr<juce::AudioFormatReader> openMp3Packets (juce::AudioFormat& format, std::unique_ptr<SourceFileAccess>& stream,
                                                        juce::Range<juce::int64> bytes)
{
    // Pass only audio packets to JUCE. It can read an uninitialized count from a Xing
    // header without that field. Keep the verified handle for fallback if opening fails.
    struct AudioPackets final : juce::SubregionStream
    {
        using juce::SubregionStream::SubregionStream;
        std::unique_ptr<SourceFileAccess> owner;
    };
    auto packets = std::make_unique<AudioPackets> (stream.get(), bytes.getStart(), bytes.getLength(), false);
    std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (packets.get(), false));
    if (reader != nullptr)
    {
        packets->owner = std::move (stream);
        packets.release(); // Owned by the reader.
    }
    return reader;
}

// Decodes the wanted spans, which count from the first real sample, and records in the window the ones that decoded.
std::unique_ptr<juce::AudioFormatReader> decodeMp3Spans (juce::AudioFormat& format, juce::AudioFormatReader& reader,
                                                        SourceFileAccess& source, const SourceVersion& version,
                                                        const std::vector<FrameRange>& wanted, juce::int64 firstFrame,
                                                        const Mp3Scan& scan, Mp3ReadWindow& window,
                                                        const std::atomic_bool* cancelled)
{
    auto raw = wanted;
    for (auto& span : raw)
        span += firstFrame;
    // The spans are ordered and split at every cut boundary. Only a suffix can
    // reach the incomplete packet. Never let JUCE turn it into a successful WAV.
    if (scan.truncatedAt)
        std::erase_if (raw, [&] (FrameRange span) { return span.getEnd() > *scan.truncatedAt; });
    auto pcm = cacheMp3Audio (format, reader, source, version, raw, scan.index.get(), cancelled);
    window.cachedFrames = joinTouchingSpans (std::span (wanted).first (pcm.completeRanges));
    return std::move (pcm.reader);
}
#endif

// What happened when one decoder tried a track. An opener that returns tryNext must leave the source's stream in
// place for the next decoder. A failure stops the search, with an empty error when there's nothing specific to report.
struct OpenResult
{
    enum class Status { opened, tryNext, failed };

    static OpenResult opened (std::unique_ptr<juce::AudioFormatReader> reader) { return { Status::opened, std::move (reader), {} }; }
    static OpenResult tryNext() { return { Status::tryNext, {}, {} }; }
    static OpenResult failed (AudioOpenError reason = {}) { return { Status::failed, {}, std::move (reason) }; }

    Status status;
    std::unique_ptr<juce::AudioFormatReader> reader;
    AudioOpenError error;
};

struct TrackSource
{
    const juce::File& file;
    std::unique_ptr<SourceFileAccess> stream;
    const SourceVersion& version;
    const std::optional<GaplessInfo> gapless;
    const std::atomic_bool* cancelled;
    bool isCancelled() const { return cancelled != nullptr && cancelled->load(); }
};

// For decoders with nothing to fall back on.
OpenResult openedOrFailed (std::unique_ptr<juce::AudioFormatReader> reader, const TrackSource& source)
{
    return reader != nullptr ? OpenResult::opened (trimToRealAudio (std::move (reader), source.gapless)) : OpenResult::failed();
}

// The reader takes the stream on success. Otherwise the stream stays with the source.
std::unique_ptr<juce::AudioFormatReader> createReader (juce::AudioFormat& format, TrackSource& source)
{
    std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (source.stream.get(), false));
    if (reader != nullptr)
        source.stream.release(); // Owned by the reader.
    return reader;
}

#if JUCE_USE_WINDOWS_MEDIA_FORMAT
OpenResult openWindowsMedia (juce::AudioFormat& format, TrackSource& source)
{
    return openedOrFailed (openWindowsMediaReader (format, std::move (source.stream), source.version, source.cancelled), source);
}
#endif

OpenResult openAiff (juce::AudioFormat& format, TrackSource& source)
{
    // A truncated SSND can leave JUCE without a sound-data offset despite a valid COMM.
    if (! countAiffSoundBytes (*source.stream, source.cancelled))
        return OpenResult::failed ({ format.getFormatName(), source.isCancelled() ? "Export cancelled." : damagedAiff });

    auto reader = createReader (format, source);
    if (reader == nullptr)
        return OpenResult::tryNext();
    if (auto error = aiffDecodingError (*reader); error.isNotEmpty())
        return OpenResult::failed ({ reader->getFormatName(), std::move (error) });
    return OpenResult::opened (trimToRealAudio (std::move (reader), source.gapless));
}

OpenResult openGeneral (juce::AudioFormat& format, TrackSource& source)
{
    auto reader = createReader (format, source);
    if (reader == nullptr)
        return OpenResult::tryNext();
    return OpenResult::opened (trimToRealAudio (reorderSurroundChannels (format, std::move (reader)), source.gapless));
}

#if JUCE_USE_MP3AUDIOFORMAT
OpenResult openMp3 (juce::AudioFormat& format, TrackSource& source, Mp3ReadWindow* window)
{
    auto& stream = source.stream;
    Mp3Scan scan;
    if (const auto start = findMp3Start (*stream))
    {
        if (start->lowRate)
        {
            if (auto reader = openLowRateMp3Reader (format, *stream, start->offset, source.version, source.cancelled))
                return OpenResult::opened (trimToRealAudio (std::move (reader), source.gapless));
            return OpenResult::tryNext(); // Leave Windows Media available when the native decoder fails to open.
        }
        scan = cachedMp3Scan (*stream, start->offset, source.version, source.cancelled);
        if (source.isCancelled())
            return OpenResult::failed();

        // The waveform reads at arbitrary positions. JUCE's own seek can land a frame away
        // from what preview and export decode, so read it through the frame index instead.
        if (window == nullptr && scan.index != nullptr)
        {
            std::unique_ptr<juce::InputStream> input (std::move (stream));
            if (auto reader = openRandomAccessMp3Reader (input, scan.index))
                return OpenResult::opened (trimToRealAudio (std::move (reader), source.gapless));
            stream.reset (static_cast<SourceFileAccess*> (input.release()));
        }
    }
    if (source.isCancelled() || ! stream->setPosition (0))
        return OpenResult::failed();

    auto& verifiedStream = *stream; // Stays valid once the reader owns it.
    auto reader = scan.frames ? openMp3Packets (format, stream, scan.frames->bytes) : createReader (format, source);
    if (reader == nullptr)
        return OpenResult::tryNext();

    if (scan.frames && reader->sampleRate == scan.frames->sampleRate)
        reader->lengthInSamples = scan.frames->samples;
    if (window != nullptr)
    {
        const auto playable = realAudioRange (*reader, source.gapless);
        window->trackFrames = playable.getLength();
        const auto wanted = requestedSpans (*window);
        if (! wanted.empty())
        {
            // The spans already count from the first real sample, so the result must not be trimmed again.
            auto cuts = decodeMp3Spans (format, *reader, verifiedStream, source.version, wanted, playable.getStart(),
                                        scan, *window, source.cancelled);
            return cuts != nullptr ? OpenResult::opened (std::move (cuts))
                                   : OpenResult::failed ({ reader->getFormatName(), undecodableMp3 });
        }
    }
    return OpenResult::opened (trimToRealAudio (std::move (reader), source.gapless));
}
#endif

OpenResult openWithFormat (juce::AudioFormat& format, TrackSource& source, [[maybe_unused]] Mp3ReadWindow* mp3Window)
{
   #if JUCE_USE_MP3AUDIOFORMAT
    if (dynamic_cast<juce::MP3AudioFormat*> (&format) != nullptr)
        return openMp3 (format, source, mp3Window);
   #endif
   #if JUCE_USE_WINDOWS_MEDIA_FORMAT
    // Windows Media is registered last, including as a fallback for MP3.
    if (dynamic_cast<juce::WindowsMediaAudioFormat*> (&format) != nullptr)
        return openWindowsMedia (format, source);
   #endif
    if (dynamic_cast<juce::AiffAudioFormat*> (&format) != nullptr)
        return openAiff (format, source);
    return openGeneral (format, source);
}

OpenResult openTrack (juce::AudioFormatManager& formats, TrackSource& source, Mp3ReadWindow* mp3Window)
{
    if (! source.stream->setPosition (0))
        return OpenResult::failed();
    if (hasAacCandidateExtension (source.file))
        return openedOrFailed (openAacReader (source.file, std::move (source.stream), source.cancelled), source);

    // Keep JUCE's file-based decoder order, but decode from the verified file handle.
    for (auto* format : formats)
    {
        if (! format->canHandleFile (source.file))
            continue;
        if (! source.stream->setPosition (0))
            return OpenResult::failed();
        auto result = openWithFormat (*format, source, mp3Window);
        if (result.status != OpenResult::Status::tryNext)
            return result;
    }
    return OpenResult::failed();
}

} // namespace

std::unique_ptr<juce::AudioFormatReader> openTrackReader (juce::AudioFormatManager& formats, const juce::File& file,
                                                        std::unique_ptr<SourceFileAccess> stream, const SourceVersion& version,
                                                        const std::atomic_bool* cancelled, AudioOpenError* failure,
                                                        Mp3ReadWindow* mp3Window)
{
    auto gapless = readGaplessInfo (*stream, file);
    TrackSource source { file, std::move (stream), version, std::move (gapless), cancelled };
    auto result = openTrack (formats, source, mp3Window);
    if (failure != nullptr && result.error.message.isNotEmpty())
        *failure = std::move (result.error);
    return std::move (result.reader);
}

std::unique_ptr<juce::AudioFormatReader> openAudioReader (juce::AudioFormatManager& formats, const juce::File& file,
                                                         const std::atomic_bool* cancelled, AudioOpenError* failure)
{
    if (failure != nullptr)
        *failure = {};

    const auto sharing = hasAacCandidateExtension (file) ? SourceFileAccess::Sharing::blockWriters : SourceFileAccess::Sharing::allowWriters;
    auto stream = std::make_unique<SourceFileAccess> (file, sharing);
    const auto version = stream->version();
    if (! version)
    {
        if (failure != nullptr)
            failure->message = sourceAccessError (*stream);
        return {};
    }
    return openTrackReader (formats, file, std::move (stream), *version, cancelled, failure);
}

AudioOpenError describeAudioOpenFailure (const juce::AudioFormatManager& formats, const juce::File& file,
                                        const juce::AudioFormatReader* unusableReader)
{
    if (unusableReader != nullptr)
        return { unusableReader->getFormatName(),
                 "Could not open a usable audio stream.\nReader used " + unusableReader->getFormatName() + "." };

    juce::StringArray candidates;
    if (hasAacCandidateExtension (file))
        candidates.add (aacDecoderName);
    else
        for (auto* format : formats)
            if (format->canHandleFile (file))
                candidates.addIfNotAlreadyThere (format->getFormatName());

    const auto extension = file.getFileExtension().toLowerCase();
    if (candidates.isEmpty())
    {
        if (extension.isEmpty())
            return { {}, "CrateSnip needs a file extension to choose an audio decoder." };
        return { {}, "CrateSnip has no decoder for " + extension + " files." };
    }

    const auto names = candidates.joinIntoString (", ");
    return { names, "Could not decode this " + extension + " file.\nTried " + names + "." };
}

} // namespace cratesnip
