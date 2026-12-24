#include "TemporaryExport.h"
#include "RegionExport.h"

#include <array>
#include <cstring>
#include <cwchar>
#include <span>
#include <string>

namespace cratesnip
{

bool exceedsWindowsPathLimit (const juce::String& path)
{
    // CrateSnip uses ordinary Win32 paths, which count UTF-16 units and the terminating null.
    return std::wcslen (path.toWideCharPointer()) >= MAX_PATH && ! path.startsWith (R"(\\?\)");
}

namespace
{

constexpr auto temporaryExportPrefix = ".cratesnip-";
constexpr auto temporaryExportSuffix = ".tmp";

bool isTemporaryExportName (const juce::String& name)
{
    // Uuid::toString emits 32 lowercase hex digits with the version and variant of a generated UUID.
    const auto prefixLength = juce::String (temporaryExportPrefix).length();
    const auto suffixLength = juce::String (temporaryExportSuffix).length();
    if (name.length() != prefixLength + 32 + suffixLength || ! name.startsWith (temporaryExportPrefix)
        || ! name.endsWith (temporaryExportSuffix))
        return false;

    const auto id = name.substring (prefixLength, prefixLength + 32);
    return id.containsOnly ("0123456789abcdef") && id[12] == '4' && juce::String ("89ab").containsChar (id[16]);
}

// The temporary name can be longer than the finished WAV's. Open it with a long-path prefix
// when needed, so the folder only has to fit the finished WAV's path.
juce::String withLongPathPrefix (const juce::String& path)
{
    if (path.startsWith (R"(\\?\)"))
        return path;
    if (path.startsWith (R"(\\)"))
        return R"(\\?\UNC\)" + path.substring (2);
    return R"(\\?\)" + path;
}

} // namespace

TemporaryExport::TemporaryExport (const juce::File& folder, bool inspectWavHeader)
{
    const DWORD access = GENERIC_WRITE | DELETE | (inspectWavHeader ? GENERIC_READ : 0);
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        auto path = folder.getChildFile (temporaryExportPrefix + juce::Uuid().toString() + temporaryExportSuffix)
                          .getFullPathName();
        if (exceedsWindowsPathLimit (path))
            path = withLongPathPrefix (path);

        handle = CreateFileW (path.toWideCharPointer(), access, 0, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (isOpen())
        {
            // Windows deletes the file when its handle closes, including when CrateSnip crashes.
            // publish() cancels the deletion just before the rename.
            setDeletePending (true);
            break;
        }

        openError = GetLastError();
        if (openError != ERROR_ALREADY_EXISTS && openError != ERROR_FILE_EXISTS)
            break;
    }
}

TemporaryExport::~TemporaryExport()
{
    if (! isOpen())
        return;

    if (! published)
        setDeletePending (true);
    CloseHandle (handle);
}

bool TemporaryExport::Stream::write (const void* data, size_t bytes)
{
    DWORD written = 0;
    if (bytes > MAXDWORD || ! WriteFile (destination.handle, data, static_cast<DWORD> (bytes), &written, nullptr)
        || written != bytes)
        destination.failed = true;
    position += written;
    return ! destination.failed;
}

bool TemporaryExport::Stream::setPosition (juce::int64 newPosition)
{
    LARGE_INTEGER offset {};
    offset.QuadPart = newPosition;
    if (! SetFilePointerEx (destination.handle, offset, nullptr, FILE_BEGIN))
    {
        destination.failed = true;
        return false;
    }
    position = newPosition;
    return true;
}

bool TemporaryExport::clearWavSpeakerMask (juce::uint32 expectedMask)
{
    const auto readAt = [this] (juce::int64 position, std::span<juce::uint8> bytes)
    {
        LARGE_INTEGER offset {};
        offset.QuadPart = position;
        DWORD read = 0;
        return SetFilePointerEx (handle, offset, nullptr, FILE_BEGIN)
               && ReadFile (handle, bytes.data(), static_cast<DWORD> (bytes.size()), &read, nullptr)
               && read == bytes.size();
    };

    LARGE_INTEGER size {};
    std::array<juce::uint8, 12> riff {};
    if (failed || ! GetFileSizeEx (handle, &size) || ! readAt (0, riff)
        || (std::memcmp (riff.data(), "RIFF", 4) != 0 && std::memcmp (riff.data(), "RF64", 4) != 0)
        || std::memcmp (riff.data() + 8, "WAVE", 4) != 0)
        return false;

    for (juce::int64 position = 12; position <= size.QuadPart - 8;)
    {
        std::array<juce::uint8, 8> chunk {};
        if (! readAt (position, chunk) || std::memcmp (chunk.data(), "data", 4) == 0)
            return false;

        const auto payload = position + 8;
        const auto length = static_cast<juce::int64> (juce::ByteOrder::littleEndianInt (chunk.data() + 4));
        if (length + (length & 1) > size.QuadPart - payload)
            return false;

        if (std::memcmp (chunk.data(), "fmt ", 4) == 0)
        {
            // WAVEFORMATEXTENSIBLE stores dwChannelMask at byte 20 of the fmt payload.
            constexpr int maskOffset = 20;
            constexpr auto extensibleFormatTag = 0xfffe;
            std::array<juce::uint8, maskOffset + 4> format {};
            if (length < 40 || ! readAt (payload, format)
                || juce::ByteOrder::littleEndianShort (format.data()) != extensibleFormatTag
                || juce::ByteOrder::littleEndianInt (format.data() + maskOffset) != expectedMask)
                return false;

            Stream stream (*this);
            return stream.setPosition (payload + maskOffset) && stream.writeInt (0);
        }

        position = payload + length + (length & 1);
    }

    return false;
}

bool TemporaryExport::flush()
{
    if (! FlushFileBuffers (handle))
        failed = true;
    return ! failed;
}

DWORD TemporaryExport::publish (const juce::File& target)
{
    const std::wstring path (target.getFullPathName().toWideCharPointer());
    const auto nameBytes = path.size() * sizeof (wchar_t);
    const auto infoBytes = sizeof (FILE_RENAME_INFO) + nameBytes;
    juce::HeapBlock<FILE_RENAME_INFO> info;
    info.calloc (1, infoBytes);
    if (info.get() == nullptr)
        return ERROR_NOT_ENOUGH_MEMORY;

    info->FileNameLength = static_cast<DWORD> (nameBytes);
    std::memcpy (info->FileName, path.c_str(), nameBytes + sizeof (wchar_t));

    // A file waiting for deletion can't be renamed.
    if (deletePending && ! setDeletePending (false))
        return GetLastError();

    // ReplaceIfExists stays false. The handle identifies the file we created.
    if (! SetFileInformationByHandle (handle, FileRenameInfo, info.get(), static_cast<DWORD> (infoBytes)))
    {
        const auto error = GetLastError();
        setDeletePending (true);
        return error;
    }

    published = true;
    return ERROR_SUCCESS;
}

bool TemporaryExport::setDeletePending (bool deleteOnClose)
{
    FILE_DISPOSITION_INFO disposition { static_cast<BOOLEAN> (deleteOnClose) };
    if (! SetFileInformationByHandle (handle, FileDispositionInfo, &disposition, sizeof (disposition)))
        return false;

    deletePending = deleteOnClose;
    return true;
}

int deleteLeftoverExports (const juce::File& folder)
{
    if (folder == juce::File())
        return 0;

    // The search pattern and temporary paths can exceed MAX_PATH even when a WAV fits.
    const auto extendedFolder = juce::File::createFileWithoutCheckingPath (withLongPathPrefix (folder.getFullPathName()));
    int deleted = 0;
    for (const auto& entry : juce::RangedDirectoryIterator (extendedFolder, false,
                                                             juce::String (temporaryExportPrefix) + "*" + temporaryExportSuffix,
                                                             juce::File::findFiles))
    {
        const auto& file = entry.getFile();
        if (! isTemporaryExportName (file.getFileName()) || file.isSymbolicLink())
            continue;

        // An export in progress holds its file open without sharing, so Windows refuses to delete it.
        if (DeleteFileW (file.getFullPathName().toWideCharPointer()))
            ++deleted;
    }
    return deleted;
}

} // namespace cratesnip
