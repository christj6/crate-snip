#pragma once

#include "Gapless.h"

#include <memory>

namespace cratesnip
{

/** Reads a standard-rate MP3 at any position with the same samples as JUCE's continuous decode from the
    first frame. JUCE's own seek can land a frame away from the continuous decode, so a random read starts
    a fresh decoder one frame early instead. Synthetic silent frames ahead of it restore the bit reservoir
    and the synthesis filter's phase, so it doesn't need to decode from the start of the file.

    Reads at increasing positions continue the current decoder. The reader owns the stream.
*/
std::unique_ptr<juce::AudioFormatReader> makeMp3FrameReader (std::unique_ptr<juce::InputStream>,
                                                            std::shared_ptr<const Mp3FrameIndex>);

} // namespace cratesnip
