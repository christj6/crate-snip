#include "WindowsAudio.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <iostream>

int runAacAudioTests()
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

    const auto folder = juce::File::createTempFile ("CrateSnipSweep");
    if (! folder.createDirectory())
    {
        check (false, "create sweep test folder");
        return failures;
    }

    const auto cacheFile = [&] (const juce::String& id) { return folder.getChildFile ("CrateSnip-AAC-" + id + ".tmp"); };
    const auto leftover = cacheFile (juce::Uuid().toString());
    const auto inUse = cacheFile (juce::Uuid().toString());
    const auto id = juce::Uuid();
    const auto hex = id.toString();
    const std::array lookalikes { cacheFile ("leftover"),
                                 cacheFile (id.toDashedString()),
                                 cacheFile (hex.replaceSection (31, 1, "g")),
                                 cacheFile (hex.replaceSection (12, 1, "1")),
                                 cacheFile (hex.replaceSection (16, 1, "7")),
                                 folder.getChildFile ("Other-AAC-file.tmp") };
    const juce::ScopeGuard removeFixtures { [&]
    {
        leftover.deleteFile();
        inUse.deleteFile();
        for (const auto& file : lookalikes)
            file.deleteFile();
        folder.deleteFile();
    } };

    check (leftover.replaceWithText ("decoded audio"), "create a stale cache with a generated filename");
    check (inUse.replaceWithText ("decoded audio"), "create an active cache with a generated filename");
    for (const auto& file : lookalikes)
        check (file.replaceWithText ("unrelated data"), "create a lookalike file");
    if (failures != 0)
        return failures;

    // The editor keeps its cache open without sharing.
    const auto handle = CreateFileW (inUse.getFullPathName().toWideCharPointer(), GENERIC_READ | GENERIC_WRITE, 0,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        check (false, "open the in-use fixture");
        return failures;
    }
    const juce::ScopeGuard closeCache { [&] { CloseHandle (handle); } };

    const auto deleted = cratesnip::deleteLeftoverDecodedAac (folder);
    check (deleted == 1 && ! leftover.exists(), "only the stale cache is removed");
    check (inUse.existsAsFile(), "an in-use cache is preserved");
    for (const auto& file : lookalikes)
        check (file.existsAsFile(), ("cleanup preserves " + file.getFileName()).toRawUTF8());
    return failures;
}
