#pragma once

#include "Region.h"
#include "SourceFile.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>

namespace cratesnip
{

/** Where temporary decoded PCM is kept while a window is open. */
juce::File pcmCacheFolder();

/** Deletes leftover PCM caches with CrateSnip's generated filename format after a power loss or
    system crash. Windows protects caches that another window has open. Returns how many were deleted.
*/
int deleteLeftoverPcmCaches (const juce::File& folder = pcmCacheFolder());

// Cache a continuous decode because random seeks in the Windows Media reader can shift sample positions.
std::unique_ptr<juce::AudioFormatReader> openWindowsMediaReader (juce::AudioFormat&,
                                                               std::unique_ptr<SourceFileAccess>,
                                                               const SourceVersion&,
                                                               const std::atomic_bool* cancelled);

struct Mp3FrameIndex;

struct CachedMp3Audio
{
    std::unique_ptr<juce::AudioFormatReader> reader;
    size_t completeRanges = 0; // How many of the wanted ranges the reader holds, counted from the first.
};

// Pack ordered, disjoint raw sample ranges into one PCM stream, using the compressed index when available.
// Damage ends the stream after the last complete range. Cancellation or a changed source returns no reader.
CachedMp3Audio cacheMp3Audio (juce::AudioFormat& format, juce::AudioFormatReader& reader,
                              SourceFileAccess& source, const SourceVersion& version,
                              std::span<const FrameRange> wanted, const Mp3FrameIndex* index,
                              const std::atomic_bool* cancelled);

// Decode indexed low-rate MP3 frames without JUCE's 1152-sample seek assumption.
std::unique_ptr<juce::AudioFormatReader> openLowRateMp3Reader (juce::AudioFormat&, SourceFileAccess&,
                                                             juce::int64 firstFrameByteOffset, const SourceVersion&,
                                                             const std::atomic_bool* cancelled);

struct PcmFormat
{
    juce::uint32 rate = 0;
    juce::uint32 channels = 0;
    juce::uint32 channelMask = 0;

    bool operator== (const PcmFormat&) const = default;
};

// A decoder appends interleaved float samples, then hands the completed cache to readers.
class DecodedAudio
{
public:
    DecodedAudio();
    ~DecodedAudio();

    DecodedAudio (const DecodedAudio&) = delete;
    DecodedAudio& operator= (const DecodedAudio&) = delete;

    bool isOpen() const;
    bool append (const void* data, juce::uint32 bytes);
    bool read (juce::int64 byteOffset, void* data, juce::uint32 bytes) const;

    PcmFormat format;
    juce::int64 frames = 0;

private:
    void* handle = nullptr;
    mutable std::mutex mutex;
};

// Reuse a decode of the same source version while at least one reader holds it.
class DecodeCache
{
public:
    using Decode = std::function<std::shared_ptr<const DecodedAudio>()>;

    std::unique_ptr<juce::AudioFormatReader> open (const SourceVersion&, const juce::String& decoderName,
                                                  const Decode&);

private:
    std::mutex mutex;
    std::optional<SourceVersion> version;
    std::weak_ptr<const DecodedAudio> audio;
};

} // namespace cratesnip
