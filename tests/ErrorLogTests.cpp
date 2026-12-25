#include "ErrorLog.h"

#include <array>
#include <iostream>

namespace
{
constexpr int sessions = 50, entriesPerSession = 10;

juce::String entryName (const juce::String& writer, int entry)
{
    return "writer-" + writer + "-entry-" + juce::String (entry) + ".";
}
} // namespace

// Runs in its own process. Each session opens and closes the log, so the writers keep competing for the file.
int runErrorLogWriter (const juce::String& path, const juce::String& writer)
{
    for (int session = 0; session < sessions; ++session)
    {
        const auto log = cratesnip::createErrorLog ("test", juce::File (path));
        juce::Logger::setCurrentLogger (log.get());
        for (int i = 0; i < entriesPerSession; ++i)
            cratesnip::logError ("Open", juce::File(), entryName (writer, session * entriesPerSession + i));
        juce::Logger::setCurrentLogger (nullptr);
    }
    return 0;
}

int runErrorLogTests()
{
    int failures = 0;
    const auto check = [&] (bool ok, const char* description)
    {
        if (! ok)
        {
            ++failures;
            std::cout << "FAIL: " << description << "\n";
        }
    };

    const juce::TemporaryFile target (".log");
    const auto& file = target.getFile();
    const auto executable = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName();
    std::array<juce::ChildProcess, 4> writers;
    for (size_t i = 0; i < writers.size(); ++i)
        check (writers[i].start (juce::StringArray { executable, "--write-error-log", file.getFullPathName(),
                                                     juce::String (static_cast<int> (i)) }),
               "start a process that writes to the log");
    for (auto& writer : writers)
        check (writer.waitForProcessToFinish (30000) && writer.getExitCode() == 0, "a log writer finishes");

    const auto text = file.loadFileAsString();
    int missing = 0;
    for (size_t i = 0; i < writers.size(); ++i)
        for (int entry = 0; entry < sessions * entriesPerSession; ++entry)
            if (! text.contains (entryName (juce::String (static_cast<int> (i)), entry)))
                ++missing;
    check (missing == 0, "windows writing to the log at the same time keep every entry");
    check (juce::StringArray::fromLines (text.trimEnd()).size() == static_cast<int> (writers.size()) * sessions * entriesPerSession,
           "each log entry stays on its own line");

    // A log past its limit keeps the newest entries.
    check (file.replaceWithText (juce::String::repeatedString ("old entry\r\n", 30000)), "write an oversized log");
    {
        const auto log = cratesnip::createErrorLog ("test", file);
        juce::Logger::setCurrentLogger (log.get());
        cratesnip::logError ("Open", juce::File(), "newest");
        juce::Logger::setCurrentLogger (nullptr);
    }
    check (file.getSize() < 140 * 1024 && file.loadFileAsString().trimEnd().endsWith ("newest"),
           "an oversized log is trimmed and keeps the newest entry");
    return failures;
}
