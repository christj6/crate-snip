#pragma once

#include "Mp3Track.h"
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

/** Decodes from an open source that has the given version. With an MP3 window, an MP3 is decoded
    continuously through the window's cuts, and the reader holds only those parts of the track.
*/
std::unique_ptr<juce::AudioFormatReader> openTrackReader (juce::AudioFormatManager&, const juce::File&,
                                                        std::unique_ptr<SourceFileAccess>, const SourceVersion&,
                                                        const std::atomic_bool* cancelled, AudioOpenError* failure,
                                                        Mp3ReadWindow* mp3Window = nullptr);

} // namespace cratesnip
