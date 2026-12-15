#pragma once

#include "RegionAudio.h"

#if JUCE_USE_FLAC
namespace cratesnip
{

// Reads a WAV-compatible layout for a six-, seven-, or eight-channel native FLAC stream.
std::optional<juce::AudioChannelSet> readFlacSurroundLayout (juce::InputStream&, unsigned int channels,
                                                            const std::atomic_bool* cancelled);

// Returns an error if the decoder cannot supply every selected frame.
juce::String writeFlacRegion (juce::InputStream&, FrameRange, juce::AudioFormatWriter&,
                             const std::atomic_bool* cancelled);

} // namespace cratesnip
#endif
