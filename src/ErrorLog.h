#pragma once

#include <juce_core/juce_core.h>

#include <memory>

namespace cratesnip
{

/** CrateSnip.log, beside the settings file. */
juce::File errorLogFile();

/** Creates a logger for errors. Each window is its own process, so they take turns writing to the shared file.
    The background thread retries failed writes. Closing allows about five seconds for pending
    entries, which can still be lost if the log stays unavailable.
*/
std::unique_ptr<juce::Logger> createErrorLog (const juce::String& appVersion, const juce::File& = errorLogFile());

/** Adds one line to the current logger, with what was being done and to which track. */
void logError (const juce::String& action, const juce::File& track, const juce::String& message);

} // namespace cratesnip
