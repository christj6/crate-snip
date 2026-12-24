#include "RegionAudio.h"
#include "WindowsAudio.h"
#include "FlacExport.h"
#include "Gapless.h"
#include "StereoDownmix.h"

#include <juce_audio_devices/juce_audio_devices.h>

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>
#include <limits>
#include <mutex>
#include <span>
#include <string>

namespace cratesnip
{

namespace
{

constexpr auto exportPathTooLong = "The export path is too long. Shorten the filename or choose a folder with a shorter path.";

constexpr auto damagedAiff = "Could not read the AIFF audio. The source is truncated or damaged.";

std::optional<juce::int64> readAiffSoundBytes (juce::InputStream& stream, const std::atomic_bool* cancelled)
{
    const auto fileEnd = stream.getTotalLength();
    const auto savedPosition = stream.getPosition();
    const juce::ScopeGuard restorePosition { [&] { stream.setPosition (savedPosition); } };

    std::array<juce::uint8, 12> form {};
    if (fileEnd < 12 || ! stream.setPosition (0) || stream.read (form.data(), 12) != 12
        || std::memcmp (form.data(), "FORM", 4) != 0
        || (std::memcmp (form.data() + 8, "AIFF", 4) != 0 && std::memcmp (form.data() + 8, "AIFC", 4) != 0))
        return {};

    const auto formEnd = 8 + static_cast<juce::int64> (juce::ByteOrder::bigEndianInt (form.data() + 4));
    const auto end = juce::jmin (formEnd, fileEnd);
    bool sawCommon = false;
    std::optional<juce::int64> soundBytes;

    for (juce::int64 position = 12; position <= end - 8;)
    {
        std::array<juce::uint8, 8> chunk {};
        if ((cancelled != nullptr && cancelled->load()) || ! stream.setPosition (position)
            || stream.read (chunk.data(), 8) != 8)
            return {};

        const auto payload = position + 8;
        const auto size = static_cast<juce::int64> (juce::ByteOrder::bigEndianInt (chunk.data() + 4));
        if (size > end - payload)
            return {};

        if (std::memcmp (chunk.data(), "COMM", 4) == 0)
        {
            if (sawCommon || size < 18 || (size > 18 && size < 22))
                return {};
            sawCommon = true;
        }
        else if (std::memcmp (chunk.data(), "FVER", 4) == 0)
        {
            std::array<juce::uint8, 4> version {};
            if (size < 4 || stream.read (version.data(), 4) != 4)
                return {};
            const auto value = juce::ByteOrder::bigEndianInt (version.data());
            if (value != 0 && value != 0xa2805140u)
                return {};
        }
        else if (std::memcmp (chunk.data(), "SSND", 4) == 0)
        {
            std::array<juce::uint8, 8> soundHeader {};
            // JUCE uses the sample format from COMM when it reaches SSND.
            if (! sawCommon || soundBytes || size < 8 || stream.read (soundHeader.data(), 8) != 8)
                return {};
            const auto offset = static_cast<juce::int64> (juce::ByteOrder::bigEndianInt (soundHeader.data()));
            if (offset > size - 8)
                return {};

            soundBytes = size - 8 - offset;
        }

        position = payload + size + (size & 1);
    }

    return soundBytes;
}

juce::String aiffDecodingError (const juce::AudioFormatReader& reader)
{
    // Match the AIFF reader's sample conversion, rather than the writer's advertised depths.
    const auto depth = reader.bitsPerSample;
    if (depth == 32 || (! reader.usesFloatingPointData && (depth == 8 || depth == 16 || depth == 24)))
        return {};

    if (reader.getFormatName() != juce::AiffAudioFormat().getFormatName())
        return {};

    return juce::String (depth) + "-bit "
           + (reader.usesFloatingPointData ? "floating-point" : "PCM")
           + " AIFF audio is unsupported.\nConvert the file to 24-bit AIFF or WAV and reopen it.";
}

bool canReadRegion (const juce::AudioFormatReader* reader, FrameRange region)
{
    return reader != nullptr && isSupportedChannelCount (reader->numChannels)
           && aiffDecodingError (*reader).isEmpty() && ! region.isEmpty()
           && region.getStart() >= 0 && region.getEnd() <= reader->lengthInSamples;
}

bool exceedsWindowsPathLimit (const juce::String& path)
{
    // CrateSnip uses ordinary Win32 paths, which count UTF-16 units and the terminating null.
    return std::wcslen (path.toWideCharPointer()) >= MAX_PATH && ! path.startsWith (R"(\\?\)");
}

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

class TemporaryExport
{
public:
    explicit TemporaryExport (const juce::File& folder, bool inspectWavHeader)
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

    ~TemporaryExport()
    {
        if (! isOpen())
            return;

        if (! published)
            setDeletePending (true);
        CloseHandle (handle);
    }

    TemporaryExport (const TemporaryExport&) = delete;
    TemporaryExport& operator= (const TemporaryExport&) = delete;

    bool isOpen() const { return handle != INVALID_HANDLE_VALUE; }
    DWORD getOpenError() const { return openError; }

    class Stream final : public juce::OutputStream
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

    bool clearWavSpeakerMask (juce::uint32 expectedMask)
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

    bool flush()
    {
        if (! FlushFileBuffers (handle))
            failed = true;
        return ! failed;
    }

    DWORD publish (const juce::File& target)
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

private:
    bool setDeletePending (bool deleteOnClose)
    {
        FILE_DISPOSITION_INFO disposition { static_cast<BOOLEAN> (deleteOnClose) };
        if (! SetFileInformationByHandle (handle, FileDispositionInfo, &disposition, sizeof (disposition)))
            return false;

        deletePending = deleteOnClose;
        return true;
    }

    HANDLE handle = INVALID_HANDLE_VALUE;
    DWORD openError = ERROR_SUCCESS;
    bool deletePending = false;
    bool failed = false;
    bool published = false;
};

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

std::unique_ptr<juce::AudioFormatReader> makeRegionReader (std::unique_ptr<juce::AudioFormatReader> reader,
                                                         FrameRange region)
{
    if (! canReadRegion (reader.get(), region))
        return {};

    auto section = std::make_unique<juce::AudioSubsectionReader> (reader.get(), region.getStart(),
                                                                region.getLength(), true);
    reader.release();
    return section;
}

// JUCE guesses an SDDS layout for classic 7- and 8-channel WAVs without a stored mask.
static bool hasGuessedWavLayout (const juce::AudioFormatReader& reader)
{
    return (reader.numChannels == 7 || reader.numChannels == 8)
           && reader.getFormatName() == juce::WavAudioFormat().getFormatName()
           && reader.metadataValues.getValue ("ChannelMask", {}).isEmpty();
}

std::unique_ptr<juce::AudioFormatReaderSource> makePreviewSource (std::unique_ptr<juce::AudioFormatReader> reader,
                                                                  FrameRange region, bool looping)
{
    if (reader == nullptr)
        return {};

    auto layout = reader->getChannelLayout();
    if (hasGuessedWavLayout (*reader))
        layout = juce::AudioChannelSet::discreteChannels (static_cast<int> (reader->numChannels));

   #if JUCE_USE_FLAC
    // JUCE infers a canonical layout. Prefer the same speaker mask used for export.
    if (reader->numChannels > 2 && reader->getFormatName() == juce::FlacAudioFormat().getFormatName())
    {
        layout = juce::AudioChannelSet::discreteChannels (static_cast<int> (reader->numChannels));
        if (auto* input = reader->input)
        {
            const auto position = input->getPosition();
            if (auto speakers = readFlacSurroundLayout (*input, reader->numChannels, nullptr))
                layout = *speakers;
            if (! input->setPosition (position))
                return {};
        }
    }
   #endif
    auto section = downmixToStereo (makeRegionReader (std::move (reader), region), layout);
    if (section == nullptr)
        return {};

    auto preview = std::make_unique<juce::AudioFormatReaderSource> (section.get(), true);
    section.release();
    preview->setLooping (looping);
    return preview;
}

struct PreviewPcmWindow
{
    SourceVersion version;
    FrameRange frames;
    double rate;
    juce::AudioBuffer<float> samples;
};

namespace
{

constexpr juce::int64 maxShortLoopFrames = 4096;
constexpr juce::int64 loopContextFrames = 8192;

class LoopPcmReader final : public juce::AudioFormatReader
{
public:
    LoopPcmReader (std::shared_ptr<const PreviewPcmWindow> window, FrameRange region)
        : AudioFormatReader (nullptr, "MP3 file"), pcm (std::move (window)),
          firstFrame (static_cast<int> (region.getStart() - pcm->frames.getStart()))
    {
        sampleRate = pcm->rate;
        numChannels = static_cast<unsigned> (pcm->samples.getNumChannels());
        lengthInSamples = region.getLength();
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples (int* const* dest, int channels, int offset, juce::int64 start, int count) override
    {
        clearSamplesBeyondAvailableLength (dest, channels, offset, start, count, lengthInSamples);
        if (count <= 0)
            return true;

        for (int channel = 0; channel < channels; ++channel)
            if (dest[channel] != nullptr)
                juce::FloatVectorOperations::copy (reinterpret_cast<float*> (dest[channel]) + offset,
                                                   pcm->samples.getReadPointer (channel, firstFrame + static_cast<int> (start)), count);
        return true;
    }

private:
    const std::shared_ptr<const PreviewPcmWindow> pcm;
    const int firstFrame;
};

VerifiedPreview previewFromLoopCache (std::shared_ptr<const PreviewPcmWindow> cache, FrameRange region)
{
    auto reader = std::make_unique<LoopPcmReader> (cache, region);
    auto preview = std::make_unique<juce::AudioFormatReaderSource> (reader.get(), true);
    reader.release();
    preview->setLooping (true);
    return { std::move (preview), {}, std::move (cache) };
}

FrameRange padSpan (FrameRange span, juce::int64 length, juce::int64 padding)
{
    return { span.getStart() - juce::jmin (padding, span.getStart()),
             span.getEnd() + juce::jmin (padding, length - span.getEnd()) };
}

} // namespace

BufferedPreview::BufferedPreview (std::unique_ptr<juce::AudioFormatReaderSource> source, juce::TimeSliceThread& readAhead)
    : BufferingAudioSource (source.get(), readAhead, true, 32768),
      readerRate (source->getAudioFormatReader()->sampleRate),
      memoryLoop (dynamic_cast<LoopPcmReader*> (source->getAudioFormatReader()) != nullptr ? source.get() : nullptr)
{
    source.release(); // The buffering source owns the reader source.
}

void BufferedPreview::attachTo (juce::AudioTransportSource& transport)
{
    // The PCM loop can fill a playback block without disk I/O or buffering.
    juce::PositionableAudioSource* input = this;
    if (memoryLoop != nullptr)
        input = memoryLoop;
    transport.setSource (input, 0, nullptr, readerRate);
}

juce::int64 BufferedPreview::getTotalLength() const
{
    const auto length = BufferingAudioSource::getTotalLength();
    if (isLooping())
        return length;

    // JUCE checks the input cursor for EOF. Its resampler reads up to four source frames
    // ahead of playback, including fractional rounding. The reader fills that tail with silence.
    constexpr juce::int64 resamplingLookAhead = 4;
    return length + juce::jmin (resamplingLookAhead, std::numeric_limits<juce::int64>::max() - length);
}

namespace
{

#if JUCE_USE_OGGVORBIS || JUCE_USE_OPUS
class SurroundChannelReader final : public juce::AudioFormatReader
{
public:
    using ChannelOrder = std::array<int, 8>;

    SurroundChannelReader (std::unique_ptr<juce::AudioFormatReader> reader,
                           juce::AudioChannelSet outputLayout, ChannelOrder sourceChannels)
        : AudioFormatReader (nullptr, reader->getFormatName()), source (std::move (reader)),
          layout (std::move (outputLayout)), sourceForOutput (sourceChannels)
    {
        sampleRate = source->sampleRate;
        bitsPerSample = source->bitsPerSample;
        lengthInSamples = source->lengthInSamples;
        numChannels = source->numChannels;
        usesFloatingPointData = source->usesFloatingPointData;
        metadataValues = source->metadataValues;
    }

    juce::AudioChannelSet getChannelLayout() override { return layout; }

    bool readSamples (int* const* destination, int destinationChannels, int offset,
                      juce::int64 start, int count) override
    {
        const auto channels = static_cast<int> (numChannels);
        std::array<int*, 8> sourceDestinations {};
        for (int channel = 0; channel < juce::jmin (channels, destinationChannels); ++channel)
        {
            const auto sourceChannel = sourceForOutput[static_cast<size_t> (channel)];
            sourceDestinations[static_cast<size_t> (sourceChannel)] = destination[channel];
        }

        return source->readSamples (sourceDestinations.data(), channels, offset, start, count);
    }

private:
    std::unique_ptr<juce::AudioFormatReader> source;
    juce::AudioChannelSet layout;
    ChannelOrder sourceForOutput;
};
#endif

constexpr auto undecodableMp3 = "Could not decode the selected MP3 audio.";

struct Mp3ReadWindow
{
    std::span<const Region> cuts;
    std::vector<FrameRange> cachedFrames;
    juce::int64 padding = 0;
    juce::int64 trackFrames = 0;

    std::optional<FrameRange> rangeInReader (FrameRange range) const
    {
        if (cachedFrames.empty())
            return range;

        juce::int64 offset = 0;
        for (const auto span : cachedFrames)
        {
            if (span.contains (range))
                return range + (offset - span.getStart());
            offset += span.getLength();
        }
        return {};
    }

    /** True for a cut within the track that damage kept out of the cache. */
    bool failedToDecode (FrameRange range) const
    {
        return ! cachedFrames.empty() && ! range.isEmpty() && FrameRange (0, trackFrames).contains (range)
               && ! rangeInReader (range);
    }
};

#if JUCE_USE_MP3AUDIOFORMAT
std::vector<FrameRange> joinTouchingSpans (std::span<const FrameRange> ordered)
{
    std::vector<FrameRange> joined;
    for (const auto span : ordered)
    {
        if (! joined.empty() && span.getStart() <= joined.back().getEnd())
            joined.back() = joined.back().getUnionWith (span);
        else
            joined.push_back (span);
    }
    return joined;
}

// The parts of the track to decode, in order and without overlap. They're split wherever a cut starts or
// ends, so damage inside one cut leaves the audio of its neighbours complete.
std::vector<FrameRange> requestedSpans (const Mp3ReadWindow& request)
{
    const FrameRange available { 0, request.trackFrames };
    std::vector<FrameRange> spans;
    std::vector<juce::int64> edges;
    for (const auto& cut : request.cuts)
    {
        if (cut.frames.isEmpty() || ! available.contains (cut.frames))
            continue;
        spans.push_back (padSpan (cut.frames, request.trackFrames, request.padding));
        edges.push_back (cut.frames.getStart());
        edges.push_back (cut.frames.getEnd());
    }

    std::sort (spans.begin(), spans.end(), [] (FrameRange a, FrameRange b) { return a.getStart() < b.getStart(); });
    std::sort (edges.begin(), edges.end());

    std::vector<FrameRange> parts;
    auto edge = edges.cbegin();
    for (const auto span : joinTouchingSpans (spans))
    {
        auto start = span.getStart();
        for (; edge != edges.cend() && *edge <= span.getEnd(); ++edge)
        {
            if (*edge > start)
            {
                parts.push_back ({ start, *edge });
                start = *edge;
            }
        }
        if (start < span.getEnd())
            parts.push_back ({ start, span.getEnd() });
    }
    return parts;
}

struct Mp3Scan
{
    std::shared_ptr<const Mp3FrameIndex> index;
    std::optional<Mp3FrameCount> frames; // Empty when the native reader's length applies.
    std::optional<juce::int64> truncatedAt;
};

Mp3Scan cachedMp3Scan (SourceFileAccess& source, juce::int64 firstFrame,
                       const SourceVersion& version, const std::atomic_bool* cancelled)
{
    // One editor process handles one track. The cache owns offsets only, never a file handle.
    static std::mutex mutex;
    static std::optional<SourceVersion> cachedVersion;
    static Mp3Scan cachedScan;
    {
        const std::lock_guard lock (mutex);
        if (cachedVersion == version)
            return cachedScan;
    }

    Mp3Scan scan;
    if (auto index = indexStandardMp3Frames (source, firstFrame, cancelled, &scan.truncatedAt))
    {
        scan.frames = index->audio;
        scan.index = std::make_shared<const Mp3FrameIndex> (std::move (*index));
    }
    else
    {
        scan.frames = countMp3Frames (source, firstFrame, cancelled);
    }
    if (cancelled != nullptr && cancelled->load())
        return {};

    if (source.version() == version)
    {
        const std::lock_guard lock (mutex);
        cachedVersion = version;
        cachedScan = scan;
    }
    return scan;
}
#endif

std::unique_ptr<juce::AudioFormatReader> openTrackReader (juce::AudioFormatManager& formats, const juce::File& file,
                                                        std::unique_ptr<SourceFileAccess> stream, const SourceVersion& version,
                                                        const std::atomic_bool* cancelled, AudioOpenError* failure,
                                                        [[maybe_unused]] Mp3ReadWindow* mp3Window = nullptr)
{
    const auto gapless = readGaplessInfo (*stream, file);
    if (! stream->setPosition (0))
        return {};

    if (isAacInput (file))
        return trimToRealAudio (openAacReader (file, std::move (stream), cancelled), gapless);

    // Keep JUCE's file-based decoder order, but decode from the verified file handle.
    for (auto* format : formats)
    {
        if (! format->canHandleFile (file))
            continue;
        if (! stream->setPosition (0))
            break;

       #if JUCE_USE_MP3AUDIOFORMAT
        const auto nativeMp3 = dynamic_cast<juce::MP3AudioFormat*> (format) != nullptr;
        Mp3Scan scan;
        if (nativeMp3)
        {
            if (const auto start = findMp3Start (*stream))
            {
                if (start->lowRate)
                {
                    if (auto reader = openLowRateMp3Reader (*format, *stream, start->offset, version, cancelled))
                        return trimToRealAudio (std::move (reader), gapless);
                    continue; // Leave Windows Media available when the native decoder fails to open.
                }
                scan = cachedMp3Scan (*stream, start->offset, version, cancelled);
                if (cancelled != nullptr && cancelled->load())
                    break;

                // The waveform reads at arbitrary positions. JUCE's own seek can land a frame away
                // from what preview and export decode, so read it through the frame index instead.
                if (mp3Window == nullptr && scan.index != nullptr)
                {
                    std::unique_ptr<juce::InputStream> source (std::move (stream));
                    if (auto reader = openRandomAccessMp3Reader (source, scan.index))
                        return trimToRealAudio (std::move (reader), gapless);
                    stream.reset (static_cast<SourceFileAccess*> (source.release()));
                }
            }
            if ((cancelled != nullptr && cancelled->load()) || ! stream->setPosition (0))
                break;
        }
       #endif

       #if JUCE_USE_WINDOWS_MEDIA_FORMAT
        // Windows Media is registered last, including as a fallback for MP3.
        if (dynamic_cast<juce::WindowsMediaAudioFormat*> (format) != nullptr)
            return trimToRealAudio (openWindowsMediaReader (*format, std::move (stream), version, cancelled), gapless);
       #endif

        // A truncated SSND can leave JUCE without a sound-data offset despite a valid COMM.
        if (dynamic_cast<juce::AiffAudioFormat*> (format) != nullptr && ! readAiffSoundBytes (*stream, cancelled))
        {
            if (failure != nullptr)
                *failure = { format->getFormatName(), cancelled != nullptr && cancelled->load() ? "Export cancelled." : damagedAiff };
            return {};
        }

        [[maybe_unused]] auto* verifiedStream = stream.get();
        std::unique_ptr<juce::AudioFormatReader> reader;
       #if JUCE_USE_MP3AUDIOFORMAT
        if (scan.frames)
        {
            // Pass only audio packets to JUCE. It can read an uninitialized count from a Xing
            // header without that field. Keep the verified handle for fallback if opening fails.
            struct AudioPackets final : juce::SubregionStream
            {
                using juce::SubregionStream::SubregionStream;
                std::unique_ptr<SourceFileAccess> owner;
            };
            const auto bytes = scan.frames->bytes;
            auto packets = std::make_unique<AudioPackets> (stream.get(), bytes.getStart(), bytes.getLength(), false);
            reader.reset (format->createReaderFor (packets.get(), false));
            if (reader != nullptr)
            {
                packets->owner = std::move (stream);
                packets.release(); // Owned by the reader.
            }
        }
        else
       #endif
        {
            reader.reset (format->createReaderFor (stream.get(), false));
            if (reader != nullptr)
                stream.release(); // Owned by the reader.
        }

        if (reader != nullptr)
        {
            if (auto error = aiffDecodingError (*reader); error.isNotEmpty())
            {
                if (failure != nullptr)
                    *failure = { reader->getFormatName(), std::move (error) };
                return {};
            }

           #if JUCE_USE_OGGVORBIS
            if (dynamic_cast<juce::OggVorbisAudioFormat*> (format) != nullptr)
            {
                if (reader->numChannels == 3 || reader->numChannels == 5)
                {
                    // Vorbis puts the centre before the front right. WAV and stereo preview use FL, FR first.
                    constexpr SurroundChannelReader::ChannelOrder order { 0, 2, 1, 3, 4 };
                    const auto layout = reader->numChannels == 3 ? juce::AudioChannelSet::createLCR()
                                                                 : juce::AudioChannelSet::create5point0();
                    reader = std::make_unique<SurroundChannelReader> (std::move (reader), layout, order);
                }
                else if (reader->numChannels == 6)
                {
                    // Vorbis reader planes are FL, FC, FR, BL, BR, LFE.
                    constexpr SurroundChannelReader::ChannelOrder order { 0, 2, 1, 5, 3, 4 };
                    reader = std::make_unique<SurroundChannelReader> (std::move (reader), juce::AudioChannelSet::create5point1(), order);
                }
                else if (reader->numChannels == 7)
                {
                    // Vorbis 6.1 planes are FL, FC, FR, SL, SR, BC, LFE. WAV orders FL, FR, FC, LFE, BC, SL, SR.
                    constexpr SurroundChannelReader::ChannelOrder order { 0, 2, 1, 6, 5, 3, 4 };
                    const auto layout = juce::AudioChannelSet::fromWaveChannelMask (0x70f);
                    reader = std::make_unique<SurroundChannelReader> (std::move (reader), layout, order);
                }
                else if (reader->numChannels == 8)
                {
                    // Vorbis 7.1 planes are FL, FC, FR, SL, SR, BL, BR, LFE. WAV orders FL, FR, FC, LFE, BL, BR, SL, SR.
                    constexpr SurroundChannelReader::ChannelOrder order { 0, 2, 1, 7, 5, 6, 3, 4 };
                    const auto layout = juce::AudioChannelSet::fromWaveChannelMask (0x63f);
                    reader = std::make_unique<SurroundChannelReader> (std::move (reader), layout, order);
                }
            }
           #endif

           #if JUCE_USE_OPUS
            if (dynamic_cast<juce::OpusAudioFormat*> (format) != nullptr)
            {
                if (reader->numChannels == 7)
                {
                    // JUCE's Opus reader delivers SL/SR before BC. WAV places the back centre first.
                    constexpr SurroundChannelReader::ChannelOrder order { 0, 1, 2, 3, 6, 4, 5 };
                    const auto layout = juce::AudioChannelSet::fromWaveChannelMask (0x70f);
                    reader = std::make_unique<SurroundChannelReader> (std::move (reader), layout, order);
                }
                else if (reader->numChannels == 8)
                {
                    // JUCE's Opus reader delivers SL/SR before BL/BR. WAV places the back pair first.
                    constexpr SurroundChannelReader::ChannelOrder order { 0, 1, 2, 3, 6, 7, 4, 5 };
                    const auto layout = juce::AudioChannelSet::fromWaveChannelMask (0x63f);
                    reader = std::make_unique<SurroundChannelReader> (std::move (reader), layout, order);
                }
            }
           #endif

           #if JUCE_USE_MP3AUDIOFORMAT
            if (scan.frames && reader->sampleRate == scan.frames->sampleRate)
                reader->lengthInSamples = scan.frames->samples;
            if (nativeMp3 && mp3Window != nullptr)
            {
                const auto playable = realAudioRange (*reader, gapless);
                mp3Window->trackFrames = playable.getLength();
                const auto wanted = requestedSpans (*mp3Window);
                if (! wanted.empty())
                {
                    auto raw = wanted;
                    for (auto& span : raw)
                        span += playable.getStart();
                    // The spans are ordered and split at every cut boundary. Only a suffix can
                    // reach the incomplete packet. Never let JUCE turn it into a successful WAV.
                    if (scan.truncatedAt)
                        std::erase_if (raw, [&] (FrameRange span) { return span.getEnd() > *scan.truncatedAt; });
                    auto pcm = cacheMp3Audio (*format, *reader, *verifiedStream, version, raw, scan.index.get(), cancelled);
                    if (pcm.reader == nullptr && failure != nullptr)
                        *failure = { reader->getFormatName(), undecodableMp3 };
                    mp3Window->cachedFrames = joinTouchingSpans (std::span (wanted).first (pcm.completeRanges));
                    return std::move (pcm.reader);
                }
            }
           #endif

            return trimToRealAudio (std::move (reader), gapless);
        }
    }

    return {};
}

} // namespace

std::unique_ptr<juce::AudioFormatReader> openAudioReader (juce::AudioFormatManager& formats, const juce::File& file,
                                                         const std::atomic_bool* cancelled, AudioOpenError* failure)
{
    if (failure != nullptr)
        *failure = {};

    const auto sharing = isAacInput (file) ? SourceFileAccess::Sharing::blockWriters : SourceFileAccess::Sharing::allowWriters;
    auto stream = std::make_unique<SourceFileAccess> (file, sharing);
    const auto version = stream->version();
    if (! version)
    {
        if (failure != nullptr)
            failure->message = sourceAccessError (*stream);
        return {};
    }
    return openTrackReader (formats, file, std::move (stream), *version, cancelled, failure);
}

AudioOpenError describeAudioOpenFailure (const juce::AudioFormatManager& formats, const juce::File& file,
                                        const juce::AudioFormatReader* unusableReader)
{
    if (unusableReader != nullptr)
        return { unusableReader->getFormatName(),
                 "Could not open a usable audio stream.\nReader used " + unusableReader->getFormatName() + "." };

    juce::StringArray candidates;
    if (isAacInput (file))
        candidates.add (aacDecoderName);
    else
        for (auto* format : formats)
            if (format->canHandleFile (file))
                candidates.addIfNotAlreadyThere (format->getFormatName());

    const auto extension = file.getFileExtension().toLowerCase();
    if (candidates.isEmpty())
    {
        if (extension.isEmpty())
            return { {}, "CrateSnip needs a file extension to choose an audio decoder." };
        return { {}, "CrateSnip has no decoder for " + extension + " files." };
    }

    const auto names = candidates.joinIntoString (", ");
    return { names, "Could not decode this " + extension + " file.\nTried " + names + "." };
}

VerifiedPreview openVerifiedPreview (juce::AudioFormatManager& formats, const juce::File& file,
                                     const std::optional<SourceVersion>& expectedVersion, FrameRange region, bool looping,
                                     const std::atomic_bool* cancelled, std::shared_ptr<const PreviewPcmWindow> loopCache)
{
    if (! expectedVersion)
        return { {}, sourceUnavailable };

    auto stream = std::make_unique<SourceFileAccess> (file, SourceFileAccess::Sharing::allowWriters);
    if (stream->version() != expectedVersion)
        return { {}, sourceAccessError (*stream) };

    const auto mp3 = file.hasFileExtension ("mp3");
    const auto shortLoop = mp3 && looping && region.getStart() >= 0 && ! region.isEmpty()
                           && region.getLength() <= maxShortLoopFrames;
    if (cancelled != nullptr && cancelled->load())
        return {};
    if (shortLoop && loopCache != nullptr && loopCache->version == *expectedVersion && loopCache->frames.contains (region))
        return previewFromLoopCache (std::move (loopCache), region);

    const std::array cuts { Region { region, {}, {} } };
    // Use the same frame-aligned decode as export, including the window for short loop edits.
    Mp3ReadWindow decoded { cuts, {}, shortLoop ? loopContextFrames : 0, 0 };
    AudioOpenError failure;
    auto reader = openTrackReader (formats, file, std::move (stream), *expectedVersion, cancelled, &failure,
                                   mp3 ? &decoded : nullptr);
    if (failure.message.isNotEmpty())
        return { {}, std::move (failure.message) };
    if (decoded.failedToDecode (region))
        return { {}, undecodableMp3 };

    const auto cached = decoded.cachedFrames.empty() ? FrameRange() : decoded.cachedFrames.front();
    const auto cachedStart = cached.getStart();
    const auto readerRegion = region - cachedStart;
    if (shortLoop && canReadRegion (reader.get(), readerRegion))
    {
        const auto window = cached.isEmpty() ? padSpan (region, reader->lengthInSamples, loopContextFrames) : cached;
        const auto count = static_cast<int> (window.getLength());
        const auto channels = static_cast<int> (reader->numChannels);
        auto pcm = std::make_shared<PreviewPcmWindow> (PreviewPcmWindow { *expectedVersion, window, reader->sampleRate,
                                                                         juce::AudioBuffer<float> (channels, count) });
        if (reader->read (pcm->samples.getArrayOfWritePointers(), channels, window.getStart() - cachedStart, count))
            return previewFromLoopCache (std::move (pcm), region);

        return { {}, "Could not prepare the MP3 loop." };
    }

    if (auto preview = makePreviewSource (std::move (reader), readerRegion, looping))
        return { std::move (preview), {} };

    return { {}, isAacInput (file) ? "Could not read the selected AAC region." : "Could not read the selected region." };
}

juce::String stripFilenameControls (const juce::String& name)
{
    static const auto controls = []
    {
        juce::String characters;
        for (juce::juce_wchar character = 1; character < 0x20; ++character)
            characters += character;
        for (juce::juce_wchar character = 0x7f; character <= 0x9f; ++character)
            characters += character;
        return characters;
    }();
    return name.removeCharacters (controls);
}

juce::String withoutWavExtension (const juce::String& name)
{
    const auto trimmed = name.trimEnd();
    return trimmed.endsWithIgnoreCase (wavExtension) ? trimmed.dropLastCharacters (4) : name;
}

juce::String regionFilename (const Region& region)
{
    // Remove only the characters Windows forbids. JUCE's createLegalFileName also drops
    // legal characters such as # (F#m), @, comma, and semicolon.
    constexpr int maxStemLength = 128;
    const auto name = withoutWavExtension (stripFilenameControls (region.name).trim());
    auto stem = name.removeCharacters (R"(<>:"/\|?*)").substring (0, maxStemLength).trim().trimCharactersAtEnd (" .");
    if (stem.isEmpty())
        return region.suggestedFilename;

    const auto deviceName = stem.upToFirstOccurrenceOf (".", false, false).trimEnd().toUpperCase();
    const auto last = deviceName.getLastCharacter();
    const auto numberedDevice = deviceName.length() == 4
                              && (deviceName.startsWith ("COM") || deviceName.startsWith ("LPT"))
                              && ((last >= '1' && last <= '9') || last == 0xb9 || last == 0xb2 || last == 0xb3);
    if (numberedDevice || deviceName == "CON" || deviceName == "PRN" || deviceName == "AUX"
        || deviceName == "NUL" || deviceName == "CONIN$" || deviceName == "CONOUT$")
        stem = "_" + stem;

    return stem + wavExtension;
}

std::vector<Region> failedExportCuts (const std::vector<Region>& cuts, const std::vector<ExportResult>& results)
{
    std::vector<Region> failed;
    const auto attempted = juce::jmin (cuts.size(), results.size());
    for (size_t i = 0; i < attempted; ++i)
        if (results[i].error.isNotEmpty())
            failed.push_back (cuts[i]);
    return failed;
}

namespace
{

constexpr auto unreadableRegion = "Could not read the selected region.";

ExportResult exportRegionFromReader (juce::AudioFormatReader* reader, FrameRange region,
                                     const juce::File& destination, const std::atomic_bool* cancelled)
{
    if (reader != nullptr && ! isSupportedChannelCount (reader->numChannels))
        return { {}, unsupportedChannelCount };

    auto layout = reader != nullptr ? reader->getChannelLayout() : juce::AudioChannelSet();
   #if JUCE_USE_FLAC
    auto* flacInput = reader != nullptr && reader->getFormatName() == juce::FlacAudioFormat().getFormatName()
                    ? reader->input : nullptr;
   #endif
    if (! canReadRegion (reader, region))
        return { {}, unreadableRegion };

    if (reader->input != nullptr && reader->getFormatName() == juce::AiffAudioFormat().getFormatName())
    {
        const auto soundBytes = readAiffSoundBytes (*reader->input, cancelled);
        const auto bytesPerFrame = static_cast<juce::int64> (reader->numChannels) * (reader->bitsPerSample / 8);
        // Check whole frames within SSND, excluding its offset bytes and any following chunks.
        if (! soundBytes || bytesPerFrame <= 0 || region.getEnd() > *soundBytes / bytesPerFrame)
            return { {}, cancelled != nullptr && cancelled->load() ? "Export cancelled." : damagedAiff };
    }

    juce::AudioSubsectionReader section (reader, region.getStart(), region.getLength(), false);

   #if JUCE_USE_FLAC
    if (flacInput != nullptr && section.numChannels >= 3 && section.numChannels <= 8)
    {
        const auto flacLayout = readFlacSurroundLayout (*flacInput, section.numChannels, cancelled);
        if (cancelled != nullptr && cancelled->load())
            return { {}, "Export cancelled." };
        if (flacLayout)
            layout = *flacLayout;
        else if (section.numChannels > 6)
            return { {}, "Could not read a WAV-compatible speaker layout from the FLAC." };
        // The native reader supplies the standard layout as the fallback for up to 5.1.
    }
   #endif

    juce::WavAudioFormat wav;
    const auto channels = static_cast<int> (section.numChannels);
    const auto isSevenOrEightChannels = channels == 7 || channels == 8;
    if (layout.size() != channels || ! wav.isChannelLayoutSupported (layout) || hasGuessedWavLayout (*reader))
        layout = channels <= 2 ? juce::AudioChannelSet::canonicalChannelSet (channels)
                               : juce::AudioChannelSet::discreteChannels (channels);

    // JUCE only writes an extensible RIFF header when the mask is nonzero. Reserve its mask field
    // for unlabeled 7- and 8-channel exports so the finished WAV explicitly leaves those speakers unspecified.
    const auto writeZeroMask = isSevenOrEightChannels && layout.isDiscreteLayout();
    const auto temporaryMask = writeZeroMask ? (1u << channels) - 1u : 0u;
    if (writeZeroMask)
        layout = juce::AudioChannelSet::fromWaveChannelMask (static_cast<int> (temporaryMask));

    const auto requested = destination.withFileExtension (wavExtension);
    auto target = requested.getNonexistentSibling();
    if (exceedsWindowsPathLimit (target.getFullPathName()))
        return { {}, exportPathTooLong };

    TemporaryExport temporary (target.getParentDirectory(), writeZeroMask);
    if (! temporary.isOpen())
        return { {}, temporary.getOpenError() == ERROR_FILENAME_EXCED_RANGE
                        ? exportPathTooLong : "Could not write to the selected folder." };

    std::unique_ptr<juce::OutputStream> output = std::make_unique<TemporaryExport::Stream> (temporary);
    const auto options = juce::AudioFormatWriterOptions()
                             .withSampleRate (section.sampleRate)
                             .withNumChannels (channels)
                             .withBitsPerSample (24)
                             .withChannelLayout (layout);

    auto writer = wav.createWriterFor (output, options);
    if (writer == nullptr)
        return { {}, "Could not create a WAV with the source audio format." };

   #if JUCE_USE_FLAC
    if (flacInput != nullptr)
    {
        // JUCE's FLAC reader can silently zero-fill a failed seek or short decode.
        if (const auto error = writeFlacRegion (*flacInput, region, *writer, cancelled); error.isNotEmpty())
            return { {}, error };
    }
    else
   #endif
    {
        constexpr juce::int64 blockSize = 65536;
        for (juce::int64 offset = 0; offset < section.lengthInSamples;)
        {
            if (cancelled != nullptr && cancelled->load())
                return { {}, "Export cancelled." };

            const auto frames = juce::jmin (blockSize, section.lengthInSamples - offset);
            if (! writer->writeFromAudioReader (section, offset, frames))
                return { {}, "Could not finish writing the WAV." };

            offset += frames;
        }
    }

    if (! writer->flush())
        return { {}, "Could not finish writing the WAV." };

    writer.reset();
    if (writeZeroMask && ! temporary.clearWavSpeakerMask (temporaryMask))
        return { {}, "Could not write a WAV without speaker labels." };
    if (! temporary.flush())
        return { {}, "Could not finish writing the WAV." };
    if (cancelled != nullptr && cancelled->load())
        return { {}, "Export cancelled." };

    // Move within the destination folder without replacing an existing file.
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        const auto error = temporary.publish (target);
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

std::vector<ExportResult> exportMp3Batch (juce::AudioFormatManager& formats, const juce::File& source,
                                         const SourceVersion& version, const std::vector<Region>& regions,
                                         const juce::File& folder, const std::atomic_bool* cancelled)
{
    auto stream = std::make_unique<SourceFileAccess> (source);
    if (stream->version() != version)
        return std::vector<ExportResult> (regions.size(), { {}, sourceAccessError (*stream) });

    AudioOpenError failure;
    Mp3ReadWindow batch { regions };
    auto reader = openTrackReader (formats, source, std::move (stream), version, cancelled, &failure, &batch);
    if (cancelled != nullptr && cancelled->load())
        return {};
    if (reader == nullptr)
        return std::vector<ExportResult> (regions.size(), { {}, failure.message.isNotEmpty() ? failure.message : unreadableRegion });

    std::vector<ExportResult> results;
    results.reserve (regions.size());
    for (const auto& region : regions)
    {
        if (cancelled != nullptr && cancelled->load())
            break;
        const auto frames = batch.rangeInReader (region.frames);
        if (! frames)
        {
            results.push_back ({ {}, batch.failedToDecode (region.frames) ? undecodableMp3 : unreadableRegion });
            continue;
        }

        results.push_back (exportRegionFromReader (reader.get(), *frames,
                                                   folder.getChildFile (regionFilename (region)), cancelled));
    }
    return results;
}

} // namespace

ExportResult exportRegion (std::unique_ptr<juce::AudioFormatReader> reader, FrameRange region,
                           const juce::File& destination, const std::atomic_bool* cancelled)
{
    return exportRegionFromReader (reader.get(), region, destination, cancelled);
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

std::vector<ExportResult> exportRegions (const juce::File& source, SourceVersion expectedVersion,
                                         const std::vector<Region>& regions, const juce::File& folder,
                                         const std::atomic_bool* cancelled)
{
    if (regions.empty() || (cancelled != nullptr && cancelled->load()))
        return {};

    const SourceFileAccess access (source);
    if (access.version() != expectedVersion)
        return std::vector<ExportResult> (regions.size(), { {}, sourceAccessError (access) });

    deleteLeftoverExports (folder);

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    if (source.hasFileExtension ("mp3"))
        return exportMp3Batch (formats, source, expectedVersion, regions, folder, cancelled);

    std::vector<ExportResult> results;
    results.reserve (regions.size());
    for (const auto& region : regions)
    {
        if (cancelled != nullptr && cancelled->load())
            break;

        AudioOpenError failure;
        auto reader = openAudioReader (formats, source, cancelled, &failure);
        if (failure.message.isNotEmpty())
            results.push_back ({ {}, std::move (failure.message) });
        else
            results.push_back (exportRegion (std::move (reader), region.frames,
                                             folder.getChildFile (regionFilename (region)), cancelled));
    }
    return results;
}

} // namespace cratesnip
