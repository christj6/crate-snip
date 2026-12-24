#pragma once

#include "Mp3Frames.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <memory>

namespace cratesnip
{

struct PrimedMp3Reader
{
    std::unique_ptr<juce::AudioFormatReader> reader;
    juce::int64 rawStart;
};

/** Opens a forward-only decode near the cut, or from the beginning when too little audio precedes the
    cut to prime the decoder. The caller retains ownership of the source stream.
*/
std::optional<PrimedMp3Reader> openPrimedMp3Reader (juce::AudioFormat&, juce::InputStream&,
                                                   const Mp3FrameIndex&, juce::int64 rawCutStart);

/** Reads an indexed standard-rate MP3 at any position with the same samples as a continuous decode.
    JUCE's own seek can land a frame (1,152 samples) away, which shifted the zoomed-in waveform. A read at
    a new position opens a primed decode near it, and reads at increasing positions continue that decode.
    The reader takes the stream on success and leaves it with the caller otherwise.
*/
std::unique_ptr<juce::AudioFormatReader> openRandomAccessMp3Reader (std::unique_ptr<juce::InputStream>&,
                                                                   std::shared_ptr<const Mp3FrameIndex>);

} // namespace cratesnip
