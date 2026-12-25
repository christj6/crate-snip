#include "WindowsAudio.h"
#include "PcmCache.h"
#include "RegionAudio.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl.h>

#include <bit>
#include <climits>
#include <cstddef>
#include <limits>
#include <mutex>

namespace cratesnip
{
namespace
{
constexpr auto mediaFoundationUnavailable = "Windows could not start Media Foundation, which CrateSnip uses to decode AAC.\n"
                                            "On Windows N, install the Media Feature Pack.";

using Microsoft::WRL::ComPtr;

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

DecodeResult decode (const juce::File& file, std::unique_ptr<SourceFileAccess> stream,
                     const SourceVersion& version, const std::atomic_bool* cancelled)
{
    static const MediaFoundation api;
    const MediaSession session (api);
    if (! session.isReady())
        return { {}, mediaFoundationUnavailable };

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
    if (! format)
        return {};
    if (! pcm->isOpen())
        return { {}, pcm->getWriteError() };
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
                return { {}, pcm->getWriteError() };

            pcm->frames += bytesUsed / frameBytes;
        }

        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
            break;
    }

    if (pcm->frames <= 0 || input->version() != version)
        return {};
    return { std::move (pcm), {} };
}

} // namespace

bool hasAacCandidateExtension (const juce::File& file)
{
    return file.hasFileExtension ("aac;adts;m4a;mp4");
}

CachedReader openAacReader (const juce::File& file, std::unique_ptr<SourceFileAccess> stream,
                            const std::atomic_bool* cancelled)
{
    const auto version = stream->version();
    if (! version || (cancelled != nullptr && cancelled->load()))
        return {};

    // Each editor window has one track. The waveform keeps the decoded audio alive for that window.
    static DecodeCache cache;
    return cache.open (*version, aacDecoderName,
                       [&] { return decode (file, std::move (stream), *version, cancelled); });
}

} // namespace cratesnip
