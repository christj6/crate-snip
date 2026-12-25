#pragma once

#include "Gapless.h"
#include "Region.h"
#include "SourceFile.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace cratesnip
{

struct AudioOpenError
{
    juce::String decoders;
    juce::String message;
};

/** The cuts to decode, with some context around each. */
struct CutRequest
{
    std::span<const Region> cuts;
    juce::int64 padding = 0;
};

/** An opened track. The reader holds all of it, unless cachedFrames lists the parts it holds. */
struct TrackAudio
{
    std::unique_ptr<juce::AudioFormatReader> reader;
    std::vector<FrameRange> cachedFrames {};
    juce::int64 trackFrames = 0; // The whole track's length, set along with cachedFrames.
    juce::String missingAudioError {}; // Why a cut within the track may be missing from cachedFrames.

    std::optional<FrameRange> rangeInReader (FrameRange range) const
    {
        if (cachedFrames.empty())
            return range;

        juce::int64 offset = 0;
        for (const auto span : cachedFrames)
        {
            if (span.contains (range))
                return range + (offset - span.getStart());
            offset += span.getLength();
        }
        return {};
    }

    /** True for a cut within the track that's missing from the cache. missingAudioError says why. */
    bool failedToDecode (FrameRange range) const
    {
        return ! cachedFrames.empty() && ! range.isEmpty() && FrameRange (0, trackFrames).contains (range)
               && ! rangeInReader (range);
    }
};

// What happened when one decoder tried a track. An opener that returns tryNext must leave the source's stream in
// place for the next decoder. A failure stops the search, with an empty error when there's nothing specific to report.
struct OpenResult
{
    enum class Status { opened, tryNext, failed };

    static OpenResult opened (TrackAudio audio) { return { Status::opened, std::move (audio), {} }; }
    static OpenResult tryNext() { return { Status::tryNext, {}, {} }; }
    static OpenResult failed (AudioOpenError reason = {}) { return { Status::failed, {}, std::move (reason) }; }

    Status status;
    TrackAudio audio;
    AudioOpenError error;
};

/** An open track, and what every decoder needs to read it. */
struct TrackSource
{
    const juce::File& file;
    std::unique_ptr<SourceFileAccess> stream;
    const SourceVersion& version;
    const std::optional<GaplessInfo> gapless;
    const std::atomic_bool* cancelled;

    /** The reader takes the stream on success. Otherwise the stream stays here for the next decoder. */
    std::unique_ptr<juce::AudioFormatReader> createReader (juce::AudioFormat&);

    bool isCancelled() const { return cancelled != nullptr && cancelled->load(); }
};

} // namespace cratesnip
