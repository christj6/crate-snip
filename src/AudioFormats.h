#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

namespace cratesnip
{

// The extension decides how a file is handled before it's opened. It doesn't prove what's inside.

bool hasMp3Extension (const juce::File&);

/** An MP4 container, which can record its audio's encoder padding. */
bool hasMp4Extension (const juce::File&);

/** Every extension that goes to the AAC decoder, including MP4 containers that may hold another codec. */
bool hasAacCandidateExtension (const juce::File&);

// These identify the decoder that opened a file, whatever its extension. Wrapped readers keep the decoder's name.

bool isWavReader (const juce::AudioFormatReader&);
bool isAiffReader (const juce::AudioFormatReader&);
bool isFlacReader (const juce::AudioFormatReader&);

} // namespace cratesnip
