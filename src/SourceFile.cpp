#include "SourceFile.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

namespace cratesnip
{

namespace
{

juce::uint64 combineWords (DWORD high, DWORD low)
{
    return (static_cast<juce::uint64> (high) << 32) | low;
}

} // namespace

SourceFileAccess::SourceFileAccess (const juce::File& file, Sharing sharing)
{
    const auto path = file.getFullPathName();
    const DWORD shareMode = sharing == Sharing::allowWriters ? FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE
                                                             : FILE_SHARE_READ;
    auto opened = CreateFileW (path.toWideCharPointer(), GENERIC_READ, shareMode, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (opened != INVALID_HANDLE_VALUE)
        handle.reset (opened);
    else
        openError = GetLastError();
}

bool SourceFileAccess::isInUseElsewhere() const
{
    return handle == nullptr && (openError == ERROR_SHARING_VIOLATION || openError == ERROR_LOCK_VIOLATION);
}

juce::String sourceAccessError (const SourceFileAccess& access)
{
    return access.isInUseElsewhere() ? sourceInUse : sourceUnavailable;
}

void SourceFileAccess::CloseHandle::operator() (void* opened) const noexcept
{
    ::CloseHandle (opened);
}

std::optional<SourceVersion> SourceFileAccess::version() const
{
    BY_HANDLE_FILE_INFORMATION info {};
    if (handle == nullptr || ! GetFileInformationByHandle (handle.get(), &info))
        return std::nullopt;

    FILE_BASIC_INFO basic {};
    GetFileInformationByHandleEx (handle.get(), FileBasicInfo, &basic, sizeof (basic));
    return SourceVersion { info.dwVolumeSerialNumber, combineWords (info.nFileIndexHigh, info.nFileIndexLow),
                           combineWords (info.nFileSizeHigh, info.nFileSizeLow),
                           combineWords (info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime),
                           basic.ChangeTime.QuadPart };
}

juce::int64 SourceFileAccess::getTotalLength()
{
    LARGE_INTEGER length {};
    return handle != nullptr && GetFileSizeEx (handle.get(), &length) ? length.QuadPart : -1;
}

juce::int64 SourceFileAccess::getPosition()
{
    return position;
}

bool SourceFileAccess::setPosition (juce::int64 offset)
{
    if (handle == nullptr || offset < 0)
        return false;

    if (offset != position)
    {
        LARGE_INTEGER target {};
        target.QuadPart = offset;
        if (! SetFilePointerEx (handle.get(), target, nullptr, FILE_BEGIN))
            return false;
        position = offset;
    }

    return true;
}

bool SourceFileAccess::isExhausted()
{
    return position >= getTotalLength();
}

int SourceFileAccess::read (void* buffer, int count)
{
    if (handle == nullptr || count <= 0)
        return 0;

    DWORD bytesRead = 0;
    if (! ReadFile (handle.get(), buffer, static_cast<DWORD> (count), &bytesRead, nullptr))
        return 0;

    position += bytesRead;
    return static_cast<int> (bytesRead);
}

} // namespace cratesnip
