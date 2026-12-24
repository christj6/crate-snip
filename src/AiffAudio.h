#pragma once

#include "Region.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <optional>

namespace cratesnip
{

inline constexpr auto damagedAiff = "Could not read the AIFF audio. The source is truncated or damaged.";

/** Checks the chunks up to and including the sound data, and returns how many bytes of audio it holds.
    Returns nothing for a truncated or damaged file, or when cancelled. Restores the stream's position.
*/
std::optional<juce::int64> countAiffSoundBytes (juce::InputStream&, const std::atomic_bool* cancelled);

/** Explains why an AIFF's sample format can't be read. Empty when it can, and for other formats. */
juce::String aiffDecodingError (const juce::AudioFormatReader&);

/** Checks that an AIFF holds the whole region. Empty for other formats. */
juce::String checkAiffRegion (const juce::AudioFormatReader&, FrameRange, const std::atomic_bool* cancelled);

} // namespace cratesnip
