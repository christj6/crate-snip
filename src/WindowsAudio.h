#pragma once

#include "SourceFile.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <memory>

namespace cratesnip
{

inline constexpr auto aacDecoderName = "AAC (Windows Media Foundation)";

bool hasAacCandidateExtension (const juce::File&);

std::unique_ptr<juce::AudioFormatReader> openAacReader (const juce::File&, std::unique_ptr<SourceFileAccess>,
                                                      const std::atomic_bool* cancelled);

} // namespace cratesnip
