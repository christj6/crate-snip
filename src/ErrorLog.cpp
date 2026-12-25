#include "ErrorLog.h"

#include <mutex>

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

        // Closing can't wait indefinitely. After the deadline, an unlocked write is the last chance to keep the lines.
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
        while (! writeInTurn())
        {
            if (juce::Time::getMillisecondCounterHiRes() >= deadline)
            {
                writePending (false);
                break;
            }
            juce::Thread::sleep (50);
        }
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
        auto written = true;
        while (! threadShouldExit())
        {
            // Another window or program can hold the file for a while. Keep the lines until it lets go.
            wait (written ? -1 : retryMs);
            written = writeInTurn();
        }
    }

    // These return false, with the lines still pending, if the file can't be written yet.
    bool writeInTurn()
    {
        if (! hasPending())
            return true;
        if (! fileLock.enter (retryMs))
            return false;
        const auto written = writePending (true);
        fileLock.exit();
        return written;
    }

    bool writePending (bool canTrim)
    {
        const auto lines = [this]
        {
            const std::lock_guard lock (mutex);
            return pending;
        }();

        constexpr juce::int64 maxBytes = 256 * 1024, trimmedBytes = 128 * 1024;
        if (canTrim && file.getSize() > maxBytes)
            juce::FileLogger::trimFileSize (file, trimmedBytes);
        file.getParentDirectory().createDirectory();

        // With a buffer smaller than any line, writeText() writes at once and reports a failure, such as a full disk.
        juce::FileOutputStream out (file, 16);
        if (out.failedToOpen())
            return false;
        const auto end = out.getPosition();
        if (! out.writeText (lines, false, false, nullptr))
        {
            // Remove a partial write, so that trying again doesn't leave broken lines.
            out.setPosition (end);
            out.truncate();
            return false;
        }

        const std::lock_guard lock (mutex);
        pending = pending.substring (lines.length()); // Keep lines that arrived during the write.
        return true;
    }

    bool hasPending()
    {
        const std::lock_guard lock (mutex);
        return pending.isNotEmpty();
    }

    static constexpr int retryMs = 500;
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
