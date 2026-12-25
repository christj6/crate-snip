#pragma once

#include <juce_core/juce_core.h>

namespace cratesnip
{

// The start frame is included and the end frame is excluded.
using FrameRange = juce::Range<juce::int64>;

/** Extends a span by the padding on each side, within the track. */
FrameRange padSpan (FrameRange, juce::int64 length, juce::int64 padding);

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
