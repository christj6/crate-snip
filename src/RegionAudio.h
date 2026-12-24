#pragma once

#include "Region.h"
#include "SourceFile.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <optional>
#include <span>
#include <vector>

namespace cratesnip
{

// JUCE's export helper leaves one entry in its 128-slot table for a null terminator.
inline constexpr unsigned maxSupportedChannels = 127;

constexpr bool isSupportedChannelCount (unsigned channels)
{
    return channels > 0 && channels <= maxSupportedChannels;
}

inline constexpr auto unsupportedChannelCount = "CrateSnip supports audio with 1 to 127 channels.";

std::unique_ptr<juce::AudioFormatReader> makeRegionReader (std::unique_ptr<juce::AudioFormatReader>,
                                                         FrameRange);

struct AudioOpenError
{
    juce::String decoders;
    juce::String message;
};

std::unique_ptr<juce::AudioFormatReader> openAudioReader (juce::AudioFormatManager&, const juce::File&,
                                                         const std::atomic_bool* cancelled = nullptr,
                                                         AudioOpenError* failure = nullptr);

AudioOpenError describeAudioOpenFailure (const juce::AudioFormatManager&, const juce::File&,
                                        const juce::AudioFormatReader* unusableReader = nullptr);

// The rest is shared by preview and export.

/** True when the reader's audio can be decoded and holds the whole region. */
bool canReadRegion (const juce::AudioFormatReader*, FrameRange);

/** JUCE guesses an SDDS layout for classic 7- and 8-channel WAVs without a stored mask. */
bool hasGuessedWavLayout (const juce::AudioFormatReader&);

/** Extends a span by the padding on each side, within the track. */
FrameRange padSpan (FrameRange, juce::int64 length, juce::int64 padding);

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

/** Decodes from an open source that has the given version. With an MP3 window, an MP3 is decoded
    continuously through the window's cuts, and the reader holds only those parts of the track.
*/
std::unique_ptr<juce::AudioFormatReader> openTrackReader (juce::AudioFormatManager&, const juce::File&,
                                                        std::unique_ptr<SourceFileAccess>, const SourceVersion&,
                                                        const std::atomic_bool* cancelled, AudioOpenError* failure,
                                                        Mp3ReadWindow* mp3Window = nullptr);

} // namespace cratesnip
