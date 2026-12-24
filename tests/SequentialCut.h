#pragma once

#include "Region.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace cratesnip::tests
{

inline bool readSequentialCut (juce::AudioFormatReader& reader, FrameRange cut,
                               juce::AudioBuffer<float>& decoded)
{
    // Decode from frame zero so the reference cannot repeat a seek error in the cut.
    juce::AudioBuffer<float> skipped (decoded.getNumChannels(), 4096);
    for (juce::int64 position = 0; position < cut.getStart();)
    {
        const auto count = static_cast<int> (juce::jmin (juce::int64 { skipped.getNumSamples() },
                                                        cut.getStart() - position));
        if (! reader.read (skipped.getArrayOfWritePointers(), skipped.getNumChannels(), position, count))
            return false;
        position += count;
    }

    return reader.read (decoded.getArrayOfWritePointers(), decoded.getNumChannels(),
                        cut.getStart(), decoded.getNumSamples());
}

} // namespace cratesnip::tests
