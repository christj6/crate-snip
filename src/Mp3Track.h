#pragma once

#include "Region.h"
#include "TrackSource.h"

#include <optional>
#include <span>
#include <vector>

namespace cratesnip
{

inline constexpr auto undecodableMp3 = "Could not decode the selected MP3 audio.";

/** The cuts to decode from an MP3, and which parts of the track the opened reader holds. */
struct Mp3ReadWindow
{
    std::span<const Region> cuts;
    std::vector<FrameRange> cachedFrames;
    juce::int64 padding = 0;
    juce::int64 trackFrames = 0;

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

    /** True for a cut within the track that damage kept out of the cache. */
    bool failedToDecode (FrameRange range) const
    {
        return ! cachedFrames.empty() && ! range.isEmpty() && FrameRange (0, trackFrames).contains (range)
               && ! rangeInReader (range);
    }
};

#if JUCE_USE_MP3AUDIOFORMAT
/** Opens an MP3 with JUCE's decoder. With a window, the reader holds only the parts around its cuts. */
OpenResult openMp3 (juce::AudioFormat&, TrackSource&, Mp3ReadWindow*);
#endif

} // namespace cratesnip
