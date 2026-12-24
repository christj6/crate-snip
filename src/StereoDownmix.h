#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <vector>

namespace cratesnip
{

/** Left and right gains for each source channel when previewing more than two channels on stereo
    output. Front speakers go to their side, the centre and side or rear speakers go to both sides
    or their own side at -3 dB, and LFE is left out. Each output is scaled so a full-scale signal on
    every channel can't clip. Unlabeled channels use the standard WAV order for their count.
*/
std::vector<std::array<float, 2>> stereoDownmixGains (const juce::AudioChannelSet& layout, int numChannels);

/** Wraps a reader of three or more channels so it reads as stereo, mixed with stereoDownmixGains.
    Returns other readers unchanged.
*/
std::unique_ptr<juce::AudioFormatReader> downmixToStereo (std::unique_ptr<juce::AudioFormatReader>,
                                                         const juce::AudioChannelSet& layout);

} // namespace cratesnip
