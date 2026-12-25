#pragma once

#include "TrackSource.h"

namespace cratesnip
{

inline constexpr auto undecodableMp3 = "Could not decode the selected MP3 audio.";

#if JUCE_USE_MP3AUDIOFORMAT
/** Opens the whole track, for the waveform. */
OpenResult openWholeMp3 (juce::AudioFormat&, TrackSource&);

/** Decodes continuously through the cuts, for preview and export. The reader holds only those parts of a
    standard-rate MP3, and the whole of a low-rate one.
*/
OpenResult openMp3Cuts (juce::AudioFormat&, TrackSource&, const CutRequest&);
#endif

} // namespace cratesnip
