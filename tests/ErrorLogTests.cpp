#include "ErrorLog.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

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

    // An entry waits for a file that another program holds, and is written while the window is still open.
    {
        const auto log = cratesnip::createErrorLog ("test", file);
        juce::InterProcessLock otherWindow ("CrateSnip.ErrorLog");
        check (otherWindow.enter (5000), "take the log's lock");
        const auto handle = CreateFileW (file.getFullPathName().toWideCharPointer(), GENERIC_READ, 0, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        check (handle != INVALID_HANDLE_VALUE, "hold the log file open");

        juce::Logger::setCurrentLogger (log.get());
        cratesnip::logError ("Open", juce::File(), "delayed");
        juce::Logger::setCurrentLogger (nullptr);
        juce::Thread::sleep (700); // Longer than one attempt to take the lock.
        otherWindow.exit();
        juce::Thread::sleep (700); // The lock is free, but the file still can't be opened.
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle (handle);

        const auto written = [&] { return file.loadFileAsString().contains ("delayed"); };
        for (int i = 0; i < 100 && ! written(); ++i)
            juce::Thread::sleep (50);
        check (written(), "an entry is kept until the log file is free");
    }

    // An entry is also kept if the file opens but the write fails, as on a full disk. Locking the end makes it fail.
    {
        const auto log = cratesnip::createErrorLog ("test", file);
        const auto handle = CreateFileW (file.getFullPathName().toWideCharPointer(), GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        check (handle != INVALID_HANDLE_VALUE
                   && LockFile (handle, static_cast<DWORD> (file.getSize()), 0, 1024 * 1024, 0) != 0,
               "block writes to the end of the log");

        juce::Logger::setCurrentLogger (log.get());
        cratesnip::logError ("Open", juce::File(), "blocked");
        juce::Logger::setCurrentLogger (nullptr);
        juce::Thread::sleep (700); // Long enough for a write to fail.
        check (! file.loadFileAsString().contains ("blocked"), "the write is blocked");
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle (handle);

        const auto written = [&] { return file.loadFileAsString().trimEnd().endsWith ("blocked"); };
        for (int i = 0; i < 100 && ! written(); ++i)
            juce::Thread::sleep (50);
        check (written(), "an entry is kept until the write succeeds");
    }

    // If rotation can't read the whole tail, it must leave the original log intact.
    const auto history = juce::String::repeatedString ("old entry\r\n", 30000) + "recent entry\r\n";
    check (file.replaceWithText (history), "write an oversized log");
    {
        const auto handle = CreateFileW (file.getFullPathName().toWideCharPointer(), GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        check (handle != INVALID_HANDLE_VALUE
                   && LockFile (handle, static_cast<DWORD> (file.getSize() - 32768), 0, 1, 0) != 0,
               "block a read inside the part of the log to keep");
        {
            const auto log = cratesnip::createErrorLog ("test", file);
            juce::Logger::setCurrentLogger (log.get());
            cratesnip::logError ("Open", juce::File(), "during rotation");
            juce::Logger::setCurrentLogger (nullptr);
        }
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle (handle);
        const auto saved = file.loadFileAsString();
        check (saved.startsWith (history) && saved.trimEnd().endsWith ("during rotation"),
               "a failed trim preserves the existing log and the new entry");
    }

    // A later write can trim the log once the whole tail is readable.
    {
        const auto log = cratesnip::createErrorLog ("test", file);
        juce::Logger::setCurrentLogger (log.get());
        cratesnip::logError ("Open", juce::File(), "newest");
        juce::Logger::setCurrentLogger (nullptr);
    }
    const auto trimmed = file.loadFileAsString();
    check (file.getSize() < 140 * 1024 && trimmed.contains ("recent entry")
               && trimmed.contains ("during rotation") && trimmed.trimEnd().endsWith ("newest"),
           "an oversized log is trimmed and keeps the newest entry");
    return failures;
}
