#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace cratesnip
{

/** Puts the channels of a surround Ogg Vorbis or Opus reader in WAV order and labels their speakers.
    Returns other readers unchanged.
*/
std::unique_ptr<juce::AudioFormatReader> reorderSurroundChannels (juce::AudioFormat&,
                                                                 std::unique_ptr<juce::AudioFormatReader>);

} // namespace cratesnip
