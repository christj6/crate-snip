#include "WindowsAudio.h"
#include "Mp3Frames.h"
#include "Mp3Reader.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl.h>

#include <array>
#include <bit>
#include <climits>
#include <cmath>
#include <cstddef>
#include <limits>
#include <mutex>

namespace cratesnip
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr char decodedAacPrefix[] = "CrateSnip-AAC-";
constexpr char decodedAacSuffix[] = ".tmp";

bool hasDecodedCacheName (const juce::String& name)
{
    constexpr int idStart = sizeof (decodedAacPrefix) - 1;
    constexpr int idEnd = idStart + static_cast<int> (2 * juce::Uuid::size());
    constexpr int nameLength = idEnd + sizeof (decodedAacSuffix) - 1;
    if (name.length() != nameLength || ! name.startsWith (decodedAacPrefix) || ! name.endsWith (decodedAacSuffix))
        return false;

    // Uuid::toString emits lowercase hex with the version and variant of a generated UUID.
    const auto id = name.substring (idStart, idEnd);
    return id.containsOnly ("0123456789abcdef") && id[12] == '4' && juce::String ("89ab").containsChar (id[16]);
}

// Load Media Foundation only for AAC so the other formats still work when it is absent.
class MediaFoundation
{
public:
    MediaFoundation() = default;
    ~MediaFoundation()
    {
        if (readerLibrary != nullptr)
            FreeLibrary (readerLibrary);
        if (platform != nullptr)
            FreeLibrary (platform);
    }

    MediaFoundation (const MediaFoundation&) = delete;
    MediaFoundation& operator= (const MediaFoundation&) = delete;

private:
    template <typename Function>
    static Function lookup (HMODULE library, const char* name)
    {
        return library != nullptr ? std::bit_cast<Function> (GetProcAddress (library, name)) : nullptr;
    }

    HMODULE platform = LoadLibraryExW (L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE readerLibrary = LoadLibraryExW (L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);

public:
    const decltype (&MFStartup) startup = lookup<decltype (&MFStartup)> (platform, "MFStartup");
    const decltype (&MFShutdown) shutdown = lookup<decltype (&MFShutdown)> (platform, "MFShutdown");
    const decltype (&MFCreateMFByteStreamOnStream) createByteStream =
        lookup<decltype (&MFCreateMFByteStreamOnStream)> (platform, "MFCreateMFByteStreamOnStream");
    const decltype (&MFCreateSourceResolver) createResolver =
        lookup<decltype (&MFCreateSourceResolver)> (platform, "MFCreateSourceResolver");
    const decltype (&MFCreateMediaType) createType =
        lookup<decltype (&MFCreateMediaType)> (platform, "MFCreateMediaType");
    const decltype (&MFCreateSourceReaderFromMediaSource) createReader =
        lookup<decltype (&MFCreateSourceReaderFromMediaSource)> (readerLibrary, "MFCreateSourceReaderFromMediaSource");
};

class MediaSession
{
public:
    explicit MediaSession (const MediaFoundation& api) : functions (api)
    {
        if ((SUCCEEDED (comStatus) || comStatus == RPC_E_CHANGED_MODE)
            && api.startup != nullptr && api.shutdown != nullptr && api.createByteStream != nullptr
            && api.createResolver != nullptr && api.createType != nullptr && api.createReader != nullptr)
            started = SUCCEEDED (api.startup (MF_VERSION, MFSTARTUP_LITE));
    }

    ~MediaSession()
    {
        if (started)
            functions.shutdown();
        if (SUCCEEDED (comStatus))
            CoUninitialize();
    }

    bool isReady() const { return started; }

private:
    const MediaFoundation& functions;
    const HRESULT comStatus = CoInitializeEx (nullptr, COINIT_MULTITHREADED);
    bool started = false;
};

class SourceStream final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IStream, Microsoft::WRL::FtmBase>
{
public:
    explicit SourceStream (std::unique_ptr<SourceFileAccess> stream) : source (std::move (stream)) {}

    std::optional<SourceVersion> version()
    {
        const std::lock_guard lock (mutex);
        return source->version();
    }

    IFACEMETHODIMP Read (void* destination, ULONG size, ULONG* count) override
    {
        const std::lock_guard lock (mutex);
        ULONG total = 0;
        auto* bytes = static_cast<std::byte*> (destination);
        while (total < size)
        {
            const auto requested = static_cast<int> (juce::jmin (size - total, static_cast<ULONG> (INT_MAX)));
            const auto read = source->read (bytes + total, requested);
            total += static_cast<ULONG> (read);
            if (read < requested)
                break;
        }
        if (count != nullptr)
            *count = total;
        return total == size ? S_OK : S_FALSE;
    }

    IFACEMETHODIMP Seek (LARGE_INTEGER offset, DWORD origin, ULARGE_INTEGER* position) override
    {
        const std::lock_guard lock (mutex);
        juce::int64 base = 0;
        switch (origin)
        {
            case STREAM_SEEK_SET: break;
            case STREAM_SEEK_CUR: base = source->getPosition(); break;
            case STREAM_SEEK_END: base = source->getTotalLength(); break;
            default: return STG_E_INVALIDFUNCTION;
        }
        if (base < 0 || offset.QuadPart < -base || offset.QuadPart > std::numeric_limits<juce::int64>::max() - base
            || ! source->setPosition (base + offset.QuadPart))
            return STG_E_SEEKERROR;

        if (position != nullptr)
            position->QuadPart = static_cast<ULONGLONG> (source->getPosition());
        return S_OK;
    }

    IFACEMETHODIMP Stat (STATSTG* info, DWORD) override
    {
        const std::lock_guard lock (mutex);
        const auto length = source->getTotalLength();
        if (length < 0)
            return STG_E_READFAULT;

        *info = {};
        info->type = STGTY_STREAM;
        info->cbSize.QuadPart = static_cast<ULONGLONG> (length);
        info->grfMode = STGM_READ;
        return S_OK;
    }

    IFACEMETHODIMP Write (const void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }
    IFACEMETHODIMP SetSize (ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    IFACEMETHODIMP CopyTo (IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
    IFACEMETHODIMP Commit (DWORD) override { return E_NOTIMPL; }
    IFACEMETHODIMP Revert() override { return E_NOTIMPL; }
    IFACEMETHODIMP LockRegion (ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    IFACEMETHODIMP UnlockRegion (ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    IFACEMETHODIMP Clone (IStream**) override { return E_NOTIMPL; }

private:
    std::unique_ptr<SourceFileAccess> source;
    std::mutex mutex;
};

struct MediaSource
{
    ComPtr<IMFMediaSource> handle;

    ~MediaSource()
    {
        if (handle != nullptr)
            handle->Shutdown();
    }
};

struct PcmFormat
{
    UINT32 rate = 0;
    UINT32 channels = 0;
    UINT32 channelMask = 0;

    bool operator== (const PcmFormat&) const = default;
};

class DecodedAudio
{
public:
    DecodedAudio()
    {
        // Keep the existing cache filename pattern so the same startup cleanup handles all PCM caches.
        const auto file = decodedAacFolder().getChildFile (decodedAacPrefix + juce::Uuid().toString() + decodedAacSuffix);
        handle = CreateFileW (file.getFullPathName().toWideCharPointer(), GENERIC_READ | GENERIC_WRITE,
                              0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    }

    ~DecodedAudio()
    {
        if (isOpen())
            CloseHandle (handle);
    }

    DecodedAudio (const DecodedAudio&) = delete;
    DecodedAudio& operator= (const DecodedAudio&) = delete;

    bool isOpen() const { return handle != INVALID_HANDLE_VALUE; }

    bool append (const void* data, DWORD count)
    {
        DWORD written = 0;
        return WriteFile (handle, data, count, &written, nullptr) && written == count;
    }

    bool read (juce::int64 offset, void* data, DWORD count) const
    {
        const std::lock_guard lock (mutex);
        LARGE_INTEGER position {};
        position.QuadPart = offset;
        DWORD received = 0;
        return SetFilePointerEx (handle, position, nullptr, FILE_BEGIN)
            && ReadFile (handle, data, count, &received, nullptr) && received == count;
    }

    PcmFormat format;
    juce::int64 frames = 0;

private:
    HANDLE handle = INVALID_HANDLE_VALUE;
    mutable std::mutex mutex;
};

class PcmReader final : public juce::AudioFormatReader
{
public:
    PcmReader (std::shared_ptr<const DecodedAudio> pcm, const juce::String& decoderName)
        : AudioFormatReader (nullptr, decoderName), audio (std::move (pcm))
    {
        sampleRate = audio->format.rate;
        numChannels = audio->format.channels;
        lengthInSamples = audio->frames;
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    juce::AudioChannelSet getChannelLayout() override
    {
        const auto layout = juce::AudioChannelSet::fromWaveChannelMask (static_cast<juce::int32> (audio->format.channelMask));
        return layout.size() == static_cast<int> (numChannels) ? layout : AudioFormatReader::getChannelLayout();
    }

    bool readSamples (int* const* destination, int destinationChannels, int offset,
                      juce::int64 start, int count) override
    {
        if (destination == nullptr || start < 0)
            return false;

        const auto channels = static_cast<int> (numChannels);
        const auto frameBytes = static_cast<juce::int64> (numChannels * sizeof (float));
        clearSamplesBeyondAvailableLength (destination, destinationChannels, offset,
                                           juce::jmin (start, lengthInSamples), count, lengthInSamples);
        std::array<float, 8192> interleaved;
        while (count > 0)
        {
            const auto frames = juce::jmin (count, static_cast<int> (interleaved.size()) / channels);
            if (! audio->read (start * frameBytes, interleaved.data(), static_cast<DWORD> (frames * frameBytes)))
                return false;

            for (int channel = 0; channel < destinationChannels; ++channel)
                if (auto* output = reinterpret_cast<float*> (destination[channel]))
                    for (int frame = 0; frame < frames; ++frame)
                        output[offset + frame] = channel < channels ? interleaved[static_cast<size_t> (frame * channels + channel)]
                                                                    : 0.0f;
            offset += frames;
            start += frames;
            count -= frames;
        }

        return true;
    }

private:
    std::shared_ptr<const DecodedAudio> audio;
};

struct DecodeCache
{
    std::mutex mutex;
    std::optional<SourceVersion> version;
    std::weak_ptr<const DecodedAudio> audio;
};

template <typename Decode>
std::unique_ptr<juce::AudioFormatReader> openCachedPcm (DecodeCache& cache, const SourceVersion& version,
                                                      const juce::String& decoderName, Decode decode)
{
    {
        const std::lock_guard lock (cache.mutex);
        if (version == cache.version)
            if (auto pcm = cache.audio.lock())
                return std::make_unique<PcmReader> (std::move (pcm), decoderName);
    }

    auto pcm = decode();
    if (pcm == nullptr)
        return {};

    {
        const std::lock_guard lock (cache.mutex);
        cache.version = version;
        cache.audio = pcm;
    }

    return std::make_unique<PcmReader> (std::move (pcm), decoderName);
}

std::optional<PcmFormat> getPcmFormat (IMFSourceReader& reader, DWORD stream)
{
    ComPtr<IMFMediaType> type;
    GUID subtype {};
    PcmFormat format;
    UINT32 depth = 0;
    if (FAILED (reader.GetCurrentMediaType (stream, &type))
        || FAILED (type->GetGUID (MF_MT_SUBTYPE, &subtype)) || subtype != MFAudioFormat_Float
        || FAILED (type->GetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, &format.rate))
        || FAILED (type->GetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, &format.channels))
        || FAILED (type->GetUINT32 (MF_MT_AUDIO_BITS_PER_SAMPLE, &depth))
        || format.rate == 0 || ! isSupportedChannelCount (format.channels) || depth != 32)
        return {};

    type->GetUINT32 (MF_MT_AUDIO_CHANNEL_MASK, &format.channelMask);
    return format;
}

std::shared_ptr<const DecodedAudio> decode (const juce::File& file, std::unique_ptr<SourceFileAccess> stream,
                                           const SourceVersion& version, const std::atomic_bool* cancelled)
{
    static const MediaFoundation api;
    const MediaSession session (api);
    if (! session.isReady())
        return {};

    const auto input = Microsoft::WRL::Make<SourceStream> (std::move (stream));
    ComPtr<IMFByteStream> bytes;
    ComPtr<IMFSourceResolver> resolver;
    ComPtr<IUnknown> sourceObject;
    MF_OBJECT_TYPE objectType {};
    const auto fileHint = file.getFileName();
    if (input == nullptr || FAILED (api.createByteStream (input.Get(), &bytes))
        || FAILED (api.createResolver (&resolver))
        || FAILED (resolver->CreateObjectFromByteStream (bytes.Get(), fileHint.toWideCharPointer(),
                                                        MF_RESOLUTION_MEDIASOURCE, nullptr, &objectType, &sourceObject)))
        return {};

    MediaSource media;
    ComPtr<IMFSourceReader> reader;
    if (FAILED (sourceObject.As (&media.handle)) || FAILED (api.createReader (media.handle.Get(), nullptr, &reader)))
        return {};

    constexpr auto audio = static_cast<DWORD> (MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    ComPtr<IMFMediaType> native;
    GUID subtype {};
    if (FAILED (reader->GetNativeMediaType (audio, 0, &native))
        || FAILED (native->GetGUID (MF_MT_SUBTYPE, &subtype))
        || subtype != MFAudioFormat_AAC)
        return {};

    ComPtr<IMFMediaType> requested;
    if (FAILED (reader->SetStreamSelection (static_cast<DWORD> (MF_SOURCE_READER_ALL_STREAMS), FALSE))
        || FAILED (reader->SetStreamSelection (audio, TRUE))
        || FAILED (api.createType (&requested))
        || FAILED (requested->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio))
        || FAILED (requested->SetGUID (MF_MT_SUBTYPE, MFAudioFormat_Float))
        || FAILED (reader->SetCurrentMediaType (audio, nullptr, requested.Get())))
        return {};

    auto pcm = std::make_shared<DecodedAudio>();
    const auto format = getPcmFormat (*reader.Get(), audio);
    if (! pcm->isOpen() || ! format)
        return {};
    pcm->format = *format;
    for (;;)
    {
        if (cancelled != nullptr && cancelled->load())
            return {};

        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        if (FAILED (reader->ReadSample (audio, 0, nullptr, &flags, nullptr, &sample))
            || (flags & MF_SOURCE_READERF_ERROR) != 0)
            return {};

        if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0)
        {
            const auto updated = getPcmFormat (*reader.Get(), audio);
            if (! updated || (pcm->frames > 0 && *updated != pcm->format))
                return {};
            pcm->format = *updated;
        }

        if (sample != nullptr)
        {
            const auto frameBytes = static_cast<DWORD> (pcm->format.channels * sizeof (float));
            ComPtr<IMFMediaBuffer> buffer;
            BYTE* data = nullptr;
            DWORD bytesUsed = 0;
            if (FAILED (sample->ConvertToContiguousBuffer (&buffer))
                || FAILED (buffer->Lock (&data, nullptr, &bytesUsed)))
                return {};

            const auto written = bytesUsed % frameBytes == 0 && (bytesUsed == 0 || pcm->append (data, bytesUsed));
            buffer->Unlock();
            if (! written)
                return {};

            pcm->frames += bytesUsed / frameBytes;
        }

        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
            break;
    }

    return pcm->frames > 0 && input->version() == version ? pcm : nullptr;
}

std::shared_ptr<DecodedAudio> createPcmCache (juce::AudioFormatReader& reader)
{
    if (! isSupportedChannelCount (reader.numChannels) || ! std::isfinite (reader.sampleRate)
        || reader.sampleRate < 1.0 || reader.sampleRate > std::numeric_limits<UINT32>::max())
        return {};

    auto pcm = std::make_shared<DecodedAudio>();
    if (! pcm->isOpen())
        return {};
    const auto channelMask = juce::jmax (0, reader.getChannelLayout().getWaveChannelMask());
    pcm->format = { static_cast<UINT32> (reader.sampleRate), reader.numChannels, static_cast<UINT32> (channelMask) };
    return pcm;
}

bool appendDecodedRange (DecodedAudio& pcm, juce::AudioFormatReader& reader, FrameRange wanted,
                         juce::int64& position, const std::atomic_bool* cancelled)
{
    if (wanted.isEmpty() || wanted.getStart() < position)
        return false;

    // Read contiguously so JUCE never seeks within the decoded audio.
    constexpr int blockFrames = 4096;
    const auto channels = static_cast<int> (reader.numChannels);
    juce::AudioBuffer<float> block (channels, blockFrames);
    std::vector<float> interleaved (static_cast<size_t> (channels) * blockFrames);

    while (position < wanted.getEnd())
    {
        const auto frames = static_cast<int> (juce::jmin (wanted.getEnd() - position,
                                                        static_cast<juce::int64> (blockFrames)));
        if ((cancelled != nullptr && cancelled->load())
            || ! reader.read (block.getArrayOfWritePointers(), channels, position, frames))
            return false;

        const auto skip = static_cast<int> (juce::jlimit (juce::int64 { 0 }, static_cast<juce::int64> (frames),
                                                        wanted.getStart() - position));
        const auto framesToStore = frames - skip;
        position += frames;
        if (framesToStore == 0)
            continue;

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto* samples = block.getReadPointer (channel, skip);
            for (int frame = 0; frame < framesToStore; ++frame)
                interleaved[static_cast<size_t> (frame * channels + channel)] = samples[frame];
        }

        const auto bytes = static_cast<DWORD> (framesToStore * channels * sizeof (float));
        if (! pcm.append (interleaved.data(), bytes))
            return false;
        pcm.frames += framesToStore;
    }

    return true;
}

struct SequentialDecode
{
    std::shared_ptr<const DecodedAudio> audio;
    size_t completeRanges = 0;
};

// Keeps the ranges before the first one that can't be read. A forward decode can't continue past it.
SequentialDecode decodeAvailableRanges (juce::AudioFormatReader& reader, std::span<const FrameRange> wanted,
                                        const SourceFileAccess& source, const SourceVersion& version,
                                        const std::atomic_bool* cancelled)
{
    auto pcm = createPcmCache (reader);
    if (pcm == nullptr)
        return {};

    size_t complete = 0;
    juce::int64 position = 0;
    for (const auto range : wanted)
    {
        const auto framesBefore = pcm->frames;
        if (! appendDecodedRange (*pcm, reader, range, position, cancelled))
        {
            pcm->frames = framesBefore; // Leave out the part of this range that was decoded.
            break;
        }
        ++complete;
    }

    if ((cancelled != nullptr && cancelled->load()) || source.version() != version)
        return {};
    return { std::move (pcm), complete };
}

std::shared_ptr<const DecodedAudio> decodeSequentially (juce::AudioFormatReader& reader, FrameRange wanted,
                                                       const SourceFileAccess& source, const SourceVersion& version,
                                                       const std::atomic_bool* cancelled)
{
    auto decoded = decodeAvailableRanges (reader, { &wanted, 1 }, source, version, cancelled);
    return decoded.completeRanges == 1 ? std::move (decoded.audio) : nullptr;
}

} // namespace

bool isAacInput (const juce::File& file)
{
    return file.hasFileExtension ("aac;adts;m4a;mp4");
}

juce::File decodedAacFolder()
{
    return juce::File::getSpecialLocation (juce::File::tempDirectory);
}

int deleteLeftoverDecodedAac (const juce::File& folder)
{
    int deleted = 0;
    for (const auto& entry : juce::RangedDirectoryIterator (folder, false,
                                                             juce::String (decodedAacPrefix) + "*" + decodedAacSuffix,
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

std::unique_ptr<juce::AudioFormatReader> openAacReader (const juce::File& file,
                                                      std::unique_ptr<SourceFileAccess> stream,
                                                      const std::atomic_bool* cancelled)
{
    const auto version = stream->version();
    if (! version || (cancelled != nullptr && cancelled->load()))
        return {};

    // Each editor window has one track. The waveform keeps the decoded audio alive for that window.
    static DecodeCache cache;
    return openCachedPcm (cache, *version, aacDecoderName,
                          [&] { return decode (file, std::move (stream), *version, cancelled); });
}

std::unique_ptr<juce::AudioFormatReader> openWindowsMediaReader (juce::AudioFormat& format,
                                                               std::unique_ptr<SourceFileAccess> stream,
                                                               const SourceVersion& version,
                                                               const std::atomic_bool* cancelled)
{
    if (stream->version() != version || (cancelled != nullptr && cancelled->load()))
        return {};

    static DecodeCache cache;
    return openCachedPcm (cache, version, format.getFormatName(), [&]() -> std::shared_ptr<const DecodedAudio>
    {
        std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (stream.get(), false));
        if (reader == nullptr)
            return {};
        const auto* source = stream.release(); // The reader now owns the verified stream.
        const FrameRange all { 0, juce::jmax (juce::int64 { 0 }, reader->lengthInSamples) };
        return decodeSequentially (*reader, all, *source, version, cancelled);
    });
}

CachedMp3Audio cacheMp3Audio (juce::AudioFormat& format, juce::AudioFormatReader& reader,
                              SourceFileAccess& source, const SourceVersion& version,
                              std::span<const FrameRange> wanted, const Mp3FrameIndex* index,
                              const std::atomic_bool* cancelled)
{
    if (index != nullptr && index->audio.samples == reader.lengthInSamples && index->audio.sampleRate == reader.sampleRate)
    {
        // The temporary readers share the verified file handle with the whole-file reader.
        const auto filePosition = source.getPosition();
        auto pcm = createPcmCache (reader);
        if (pcm == nullptr)
            return {};

        std::optional<PrimedMp3Reader> primed;
        juce::int64 position = 0;
        for (const auto range : wanted)
        {
            if (cancelled != nullptr && cancelled->load())
                return {};

            // Adjacent ranges continue the same decode.
            if (! primed || range.getStart() != primed->rawStart + position)
            {
                primed = openPrimedMp3Reader (format, source, *index, range.getStart());
                position = 0;
            }
            if (! primed || primed->reader->numChannels != reader.numChannels
                || primed->reader->sampleRate != reader.sampleRate
                || ! appendDecodedRange (*pcm, *primed->reader, range - primed->rawStart, position, cancelled))
            {
                pcm.reset();
                break;
            }
        }

        if (! source.setPosition (filePosition) || source.version() != version)
            return {};
        if (pcm != nullptr)
            return { std::make_unique<PcmReader> (std::move (pcm), reader.getFormatName()), wanted.size() };
    }

    auto decoded = decodeAvailableRanges (reader, wanted, source, version, cancelled);
    if (decoded.completeRanges == 0)
        return {};
    return { std::make_unique<PcmReader> (std::move (decoded.audio), reader.getFormatName()), decoded.completeRanges };
}

std::unique_ptr<juce::AudioFormatReader> openLowRateMp3Reader (juce::AudioFormat& format, SourceFileAccess& stream,
                                                             juce::int64 firstFrame, const SourceVersion& version,
                                                             const std::atomic_bool* cancelled)
{
    if (stream.version() != version || (cancelled != nullptr && cancelled->load()))
        return {};

    static DecodeCache cache;
    return openCachedPcm (cache, version, format.getFormatName(), [&]() -> std::shared_ptr<const DecodedAudio>
    {
        const auto frames = countMp3Frames (stream, firstFrame, cancelled);
        if (! frames)
            return {};

        auto audio = std::make_unique<juce::SubregionStream> (&stream, frames->bytes.getStart(),
                                                            frames->bytes.getLength(), false);
        std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (audio.get(), false));
        if (reader == nullptr)
            return {};
        audio.release(); // The decoder owns the substream. The verified file stays open here.
        return decodeSequentially (*reader, { 0, frames->samples }, stream, version, cancelled);
    });
}

} // namespace cratesnip
