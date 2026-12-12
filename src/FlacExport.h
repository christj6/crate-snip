#pragma once

#include "RegionAudio.h"

#if JUCE_USE_FLAC
namespace cratesnip
{

// Returns an error if the decoder cannot supply every selected frame.
juce::String writeFlacRegion (juce::InputStream&, FrameRange, juce::AudioFormatWriter&,
                             const std::atomic_bool* cancelled);

} // namespace cratesnip
#endif
