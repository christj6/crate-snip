#pragma once

#include "Region.h"
#include "SourceFile.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <vector>

namespace cratesnip
{

struct ExportResult
{
    juce::File file;
    juce::String error;
};

std::vector<Region> failedExportCuts (const std::vector<Region>&, const std::vector<ExportResult>&);

ExportResult exportRegion (std::unique_ptr<juce::AudioFormatReader>, FrameRange,
                           const juce::File& destination, const std::atomic_bool* cancelled = nullptr);

/** Deletes unfinished exports with CrateSnip's temporary filename format, such as those a power loss
    leaves in the folder. Exports in progress keep their files open, so Windows protects them.
    Returns how many were deleted.
*/
int deleteLeftoverExports (const juce::File& folder);

std::vector<ExportResult> exportRegions (const juce::File& source, SourceVersion, const std::vector<Region>&,
                                         const juce::File& folder, const std::atomic_bool* cancelled = nullptr);

} // namespace cratesnip
