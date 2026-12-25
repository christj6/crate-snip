#pragma once

#include "PcmCache.h"
#include "SourceFile.h"

#include <atomic>
#include <memory>

namespace cratesnip
{

inline constexpr auto aacDecoderName = "AAC (Windows Media Foundation)";

bool hasAacCandidateExtension (const juce::File&);

CachedReader openAacReader (const juce::File&, std::unique_ptr<SourceFileAccess>, const std::atomic_bool* cancelled);

} // namespace cratesnip
