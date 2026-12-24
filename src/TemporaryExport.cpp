#include "TemporaryExport.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cstring>
#include <cwchar>
#include <span>
#include <string>

namespace cratesnip
{

namespace
{

constexpr auto exportPathTooLong = "The export path is too long. Shorten the filename or choose a folder with a shorter path.";
constexpr auto temporaryExportPrefix = ".cratesnip-";
constexpr auto temporaryExportSuffix = ".tmp";

bool exceedsWindowsPathLimit (const juce::String& path)
{
    // CrateSnip uses ordinary Win32 paths, which count UTF-16 units and the terminating null.
    return std::wcslen (path.toWideCharPointer()) >= MAX_PATH && ! path.startsWith (R"(\\?\)");
}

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

TemporaryExport::TemporaryExport (const juce::File& destination, juce::uint32 temporarySpeakerMask)
    : requested (destination.withFileExtension (wavExtension)), target (requested.getNonexistentSibling()),
      temporaryMask (temporarySpeakerMask)
{
    if (exceedsWindowsPathLimit (target.getFullPathName()))
    {
        openError = exportPathTooLong;
        return;
    }

    const auto folder = target.getParentDirectory();
    const DWORD access = GENERIC_WRITE | DELETE | (temporaryMask != 0 ? GENERIC_READ : 0);
    DWORD error = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        auto path = folder.getChildFile (temporaryExportPrefix + juce::Uuid().toString() + temporaryExportSuffix)
                          .getFullPathName();
        if (exceedsWindowsPathLimit (path))
            path = withLongPathPrefix (path);

        const auto opened = CreateFileW (path.toWideCharPointer(), access, 0, nullptr,
                                         CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (opened != INVALID_HANDLE_VALUE)
        {
            handle = opened;
            // Windows deletes the file when its handle closes, including when CrateSnip crashes.
            // publish() cancels the deletion just before the rename.
            setDeletePending (true);
            return;
        }

        error = GetLastError();
        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS)
            break;
    }
    openError = error == ERROR_FILENAME_EXCED_RANGE ? exportPathTooLong : "Could not write to the selected folder.";
}

TemporaryExport::~TemporaryExport()
{
    if (handle == nullptr)
        return;

    if (! published)
        setDeletePending (true);
    CloseHandle (handle);
}

class TemporaryExport::Stream final : public juce::OutputStream
{
public:
    explicit Stream (TemporaryExport& file) : destination (file) {}

    bool write (const void* data, size_t bytes) override
    {
        DWORD written = 0;
        if (bytes > MAXDWORD || ! WriteFile (destination.handle, data, static_cast<DWORD> (bytes), &written, nullptr)
            || written != bytes)
            destination.failed = true;
        position += written;
        return ! destination.failed;
    }

    void flush() override { destination.flush(); }
    juce::int64 getPosition() override { return position; }

    bool setPosition (juce::int64 newPosition) override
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

private:
    TemporaryExport& destination;
    juce::int64 position = 0;
};

std::unique_ptr<juce::OutputStream> TemporaryExport::createStream()
{
    return handle != nullptr ? std::make_unique<Stream> (*this) : nullptr;
}

bool TemporaryExport::clearWavSpeakerMask()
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
                || juce::ByteOrder::littleEndianInt (format.data() + maskOffset) != temporaryMask)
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

ExportResult TemporaryExport::publish (const std::atomic_bool* cancelled)
{
    if (temporaryMask != 0 && ! clearWavSpeakerMask())
        return { {}, "Could not write a WAV without speaker labels." };
    if (! flush())
        return { {}, "Could not finish writing the WAV." };
    if (cancelled != nullptr && cancelled->load())
        return { {}, "Export cancelled." };

    // Move within the destination folder without replacing an existing file.
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        const auto error = renameToTarget();
        if (error == ERROR_SUCCESS)
            return { target, {} };
        if (error == ERROR_FILENAME_EXCED_RANGE)
            return { {}, exportPathTooLong };

        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS)
            break;

        target = requested.getNonexistentSibling();
        if (exceedsWindowsPathLimit (target.getFullPathName()))
            return { {}, exportPathTooLong };
    }
    return { {}, "Could not save the finished WAV." };
}

juce::uint32 TemporaryExport::renameToTarget()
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
