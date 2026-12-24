#pragma once

#include "Region.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <optional>

#if JUCE_USE_FLAC
namespace cratesnip
{

// Reads a WAV-compatible layout for a native FLAC stream with three to eight channels.
std::optional<juce::AudioChannelSet> readFlacSurroundLayout (juce::InputStream&, unsigned int channels,
                                                            const std::atomic_bool* cancelled);

// Returns an error if the decoder cannot supply every selected frame.
juce::String writeFlacRegion (juce::InputStream&, FrameRange, juce::AudioFormatWriter&,
                             const std::atomic_bool* cancelled);

} // namespace cratesnip
#endif
