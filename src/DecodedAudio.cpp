#include "DecodedAudio.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

namespace cratesnip
{
namespace
{

constexpr char pcmCachePrefix[] = "CrateSnip-AAC-";
constexpr char pcmCacheSuffix[] = ".tmp";

bool hasDecodedCacheName (const juce::String& name)
{
    constexpr int idStart = sizeof (pcmCachePrefix) - 1;
    constexpr int idEnd = idStart + static_cast<int> (2 * juce::Uuid::size());
    constexpr int nameLength = idEnd + sizeof (pcmCacheSuffix) - 1;
    if (name.length() != nameLength || ! name.startsWith (pcmCachePrefix) || ! name.endsWith (pcmCacheSuffix))
        return false;

    // Uuid::toString emits lowercase hex with the version and variant of a generated UUID.
    const auto id = name.substring (idStart, idEnd);
    return id.containsOnly ("0123456789abcdef") && id[12] == '4' && juce::String ("89ab").containsChar (id[16]);
}

} // namespace

DecodedAudio::DecodedAudio()
{
    // Keep the existing cache filename pattern so the same startup cleanup handles all PCM caches.
    const auto file = pcmCacheFolder().getChildFile (pcmCachePrefix + juce::Uuid().toString() + pcmCacheSuffix);
    handle = CreateFileW (file.getFullPathName().toWideCharPointer(), GENERIC_READ | GENERIC_WRITE,
                          0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (! isOpen())
        writeError = GetLastError();
}

DecodedAudio::~DecodedAudio()
{
    if (isOpen())
        CloseHandle (handle);
}

bool DecodedAudio::isOpen() const
{
    return handle != INVALID_HANDLE_VALUE;
}

bool DecodedAudio::append (const void* data, juce::uint32 bytes)
{
    if (! isOpen())
        return false; // Keep the error from opening the file.

    DWORD written = 0;
    if (! WriteFile (handle, data, bytes, &written, nullptr))
        writeError = GetLastError();
    else if (written != bytes)
        writeError = ERROR_DISK_FULL;
    else
        return true;
    return false;
}

juce::String DecodedAudio::getWriteError() const
{
    return writeError == ERROR_SUCCESS ? juce::String() : pcmCacheError (writeError);
}

bool DecodedAudio::read (juce::int64 byteOffset, void* data, juce::uint32 bytes) const
{
    const std::lock_guard lock (mutex);
    LARGE_INTEGER position {};
    position.QuadPart = byteOffset;
    DWORD received = 0;
    return SetFilePointerEx (handle, position, nullptr, FILE_BEGIN)
        && ReadFile (handle, data, bytes, &received, nullptr) && received == bytes;
}

juce::File pcmCacheFolder()
{
    return juce::File::getSpecialLocation (juce::File::tempDirectory);
}

juce::String pcmCacheError (juce::uint32 windowsError)
{
    const auto folder = pcmCacheFolder().getFullPathName();
    if (windowsError == ERROR_DISK_FULL || windowsError == ERROR_HANDLE_DISK_FULL || windowsError == ERROR_DISK_QUOTA_EXCEEDED)
        return "There isn't enough free space for temporary audio in " + folder + ".\nFree some space and try again.";

    return "Could not write temporary audio to " + folder + ".\nWindows error " + juce::String (windowsError) + ".";
}

int deleteLeftoverPcmCaches (const juce::File& folder)
{
    int deleted = 0;
    for (const auto& entry : juce::RangedDirectoryIterator (folder, false,
                                                             juce::String (pcmCachePrefix) + "*" + pcmCacheSuffix,
                                                             juce::File::findFiles))
    {
        const auto& file = entry.getFile();
        if (! hasDecodedCacheName (file.getFileName()) || file.isSymbolicLink())
            continue;

        // An open cache was created without sharing, so Windows rejects its deletion.
        if (DeleteFileW (file.getFullPathName().toWideCharPointer()))
            ++deleted;
    }
    return deleted;
}

} // namespace cratesnip
