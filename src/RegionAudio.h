#pragma once

#include "Region.h"
#include "SourceFile.h"
#include "TrackSource.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>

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

/** Decodes the whole track from an open source that has the given version. */
std::unique_ptr<juce::AudioFormatReader> openTrackReader (juce::AudioFormatManager&, const juce::File&,
                                                        std::unique_ptr<SourceFileAccess>, const SourceVersion&,
                                                        const std::atomic_bool* cancelled, AudioOpenError* failure);

/** Like openTrackReader, but an MP3 is decoded continuously through the cuts, and the reader can hold
    only those parts of the track.
*/
TrackAudio openTrackCuts (juce::AudioFormatManager&, const juce::File&, std::unique_ptr<SourceFileAccess>,
                          const SourceVersion&, const CutRequest&, const std::atomic_bool* cancelled,
                          AudioOpenError* failure);

} // namespace cratesnip
