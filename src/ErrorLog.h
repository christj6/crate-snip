#pragma once

#include <juce_core/juce_core.h>

#include <memory>

namespace cratesnip
{

/** Creates a logger that keeps recent errors in CrateSnip.log, beside the settings file. */
std::unique_ptr<juce::Logger> createErrorLog (const juce::String& appVersion);

/** Adds one line to the current logger, with what was being done and to which track. */
void logError (const juce::String& action, const juce::File& track, const juce::String& message);

} // namespace cratesnip
