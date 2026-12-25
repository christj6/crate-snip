#include "ErrorLog.h"

#include <mutex>
#include <utility>

namespace cratesnip
{

namespace
{

class ErrorLog final : public juce::Logger,
                       private juce::Thread
{
public:
    ErrorLog (const juce::String& appVersion, const juce::File& logFile)
        : Thread ("Error log"), version (appVersion), file (logFile)
    {
        startThread();
    }

    ~ErrorLog() override
    {
        stopThread (-1);
        writePending();
    }

private:
    void logMessage (const juce::String& message) override
    {
        const auto line = juce::Time::getCurrentTime().toISO8601 (true) + "  " + version + "  " + message + "\r\n";
        {
            const std::lock_guard lock (mutex);
            pending += line;
        }
        notify();
    }

    void run() override
    {
        while (! threadShouldExit())
        {
            wait (-1);
            writePending();
        }
    }

    void writePending()
    {
        const auto lines = [this]
        {
            const std::lock_guard lock (mutex);
            return std::exchange (pending, {});
        }();
        if (lines.isEmpty())
            return;

        // Don't let another window that has stopped responding keep this one from closing.
        constexpr int lockTimeoutMs = 5000;
        const auto locked = fileLock.enter (lockTimeoutMs);
        constexpr juce::int64 maxBytes = 256 * 1024, trimmedBytes = 128 * 1024;
        if (locked && file.getSize() > maxBytes)
            juce::FileLogger::trimFileSize (file, trimmedBytes);
        file.getParentDirectory().createDirectory();
        file.appendText (lines, false, false, nullptr);
        if (locked)
            fileLock.exit();
    }

    const juce::String version;
    const juce::File file;
    juce::InterProcessLock fileLock { "CrateSnip.ErrorLog" };
    std::mutex mutex;
    juce::String pending;
};

} // namespace

juce::File errorLogFile()
{
    return juce::FileLogger::getSystemLogFileFolder().getChildFile ("CrateSnip").getChildFile ("CrateSnip.log");
}

std::unique_ptr<juce::Logger> createErrorLog (const juce::String& appVersion, const juce::File& file)
{
    return std::make_unique<ErrorLog> (appVersion, file);
}

void logError (const juce::String& action, const juce::File& track, const juce::String& message)
{
    juce::Logger::writeToLog (action + "  " + track.getFullPathName().quoted() + "  " + message.replace ("\n", " "));
}

} // namespace cratesnip
