#include "ErrorLog.h"

namespace cratesnip
{

std::unique_ptr<juce::Logger> createErrorLog (const juce::String& appVersion)
{
    // Each launch trims the log to its newest 128 KB.
    return std::unique_ptr<juce::Logger> (juce::FileLogger::createDefaultAppLogger (
        "CrateSnip", "CrateSnip.log", "CrateSnip " + appVersion));
}

void logError (const juce::String& action, const juce::File& track, const juce::String& message)
{
    juce::Logger::writeToLog (juce::Time::getCurrentTime().toISO8601 (true) + "  " + action + "  "
                              + track.getFullPathName().quoted() + "  " + message.replace ("\n", " "));
}

} // namespace cratesnip
