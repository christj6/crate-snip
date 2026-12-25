#include "Mp3Track.h"

#if JUCE_USE_MP3AUDIOFORMAT

#include "Mp3Frames.h"
#include "Mp3Reader.h"
#include "PcmCache.h"

#include <algorithm>
#include <mutex>

namespace cratesnip
{

namespace
{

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

} // namespace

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
    auto reader = scan.frames ? openMp3Packets (format, stream, scan.frames->bytes) : source.createReader (format);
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

} // namespace cratesnip

#endif
