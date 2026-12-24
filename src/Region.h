#pragma once

#include <juce_core/juce_core.h>

namespace cratesnip
{

// The start frame is included and the end frame is excluded.
using FrameRange = juce::Range<juce::int64>;

struct Region
{
    FrameRange frames;
    juce::String suggestedFilename;
    juce::String name;
};

inline constexpr auto wavExtension = ".wav";

juce::String formatTime (double seconds);
juce::String rangeText (FrameRange, double sampleRate);
juce::String stripFilenameControls (const juce::String&);
juce::String withoutWavExtension (const juce::String&);
juce::String regionFilename (const Region&);

} // namespace cratesnip
