#include "ErrorLog.h"

#include <mutex>
#include <string>

namespace cratesnip
{

namespace
{

// Keep whole UTF-8 lines. A short read or a full disk must never replace the log with a partial copy.
void trimLog (const juce::File& file)
{
    constexpr int keepBytes = 128 * 1024;
    const auto size = file.getSize();
    if (size <= 2 * keepBytes)
        return;

    // Include the preceding byte in case the retained part already starts on a line boundary.
    std::string tail (keepBytes + 1, '\0');
    {
        juce::FileInputStream input (file);
        if (! input.openedOk() || ! input.setPosition (size - keepBytes - 1)
            || input.read (tail.data(), keepBytes + 1) != keepBytes + 1)
            return;
    }
    const auto newline = tail.find ('\n');
    if (newline == std::string::npos || newline + 1 == tail.size())
        return;

    const auto count = tail.size() - newline - 1;
    juce::TemporaryFile trimmed (file);
    {
        juce::FileOutputStream output (trimmed.getFile());
        if (! output.openedOk() || ! output.write (tail.data() + newline + 1, count))
            return;
        output.flush();
        if (output.getStatus().failed())
            return;
    }

    // A buffered write can be short even when the stream reports no OS error.
    if (trimmed.getFile().getSize() == static_cast<juce::int64> (count))
        trimmed.getFile().replaceFileIn (file);
}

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
        // Even on exit, an unlocked append could be overwritten by another window trimming the log.
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
        stopThread (-1);
        for (;;)
        {
            const auto remaining = static_cast<int> (deadline - juce::Time::getMillisecondCounterHiRes());
            if (remaining <= 0 || writeInTurn (juce::jmin (remaining, retryMs)))
                break;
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
            if (! threadShouldExit())
                written = writeInTurn (retryMs);
        }
    }

    // These return false, with the lines still pending, if the file can't be written yet.
    bool writeInTurn (int timeoutMs)
    {
        if (! hasPending())
            return true;
        if (! fileLock.enter (timeoutMs))
            return false;
        const auto written = writePending();
        if (written)
            trimLog (file);
        fileLock.exit();
        return written;
    }

    bool writePending()
    {
        const auto lines = [this]
        {
            const std::lock_guard lock (mutex);
            return pending;
        }();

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
