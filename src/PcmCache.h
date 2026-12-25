#pragma once

#include "DecodedAudio.h"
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

/** A reader over cached PCM. Without one, the error is empty unless the cause is known. */
struct CachedReader
{
    std::unique_ptr<juce::AudioFormatReader> reader;
    juce::String error;
};

// Cache a continuous decode because random seeks in the Windows Media reader can shift sample positions.
CachedReader openWindowsMediaReader (juce::AudioFormat&, std::unique_ptr<SourceFileAccess>, const SourceVersion&,
                                     const std::atomic_bool* cancelled);

struct Mp3FrameIndex;

struct CachedMp3Audio
{
    std::unique_ptr<juce::AudioFormatReader> reader;
    size_t completeRanges = 0; // How many of the wanted ranges the reader holds, counted from the first.
    juce::String error;        // Why the rest are missing, if the cause is known.
};

// Pack ordered, disjoint raw sample ranges into one PCM stream, using the compressed index when available.
// Damage ends the stream after the last complete range. Cancellation or a changed source returns no reader.
CachedMp3Audio cacheMp3Audio (juce::AudioFormat& format, juce::AudioFormatReader& reader,
                              SourceFileAccess& source, const SourceVersion& version,
                              std::span<const FrameRange> wanted, const Mp3FrameIndex* index,
                              const std::atomic_bool* cancelled);

// Decode indexed low-rate MP3 frames without JUCE's 1152-sample seek assumption.
CachedReader openLowRateMp3Reader (juce::AudioFormat&, SourceFileAccess&, juce::int64 firstFrameByteOffset,
                                   const SourceVersion&, const std::atomic_bool* cancelled);

/** A finished decode. Without audio, the error is empty unless the cause is known. */
struct DecodeResult
{
    std::shared_ptr<const DecodedAudio> audio;
    juce::String error;
};

// Reuse a decode of the same source version while at least one reader holds it.
class DecodeCache
{
public:
    using Decode = std::function<DecodeResult()>;

    CachedReader open (const SourceVersion&, const juce::String& decoderName, const Decode&);

private:
    std::mutex mutex;
    std::optional<SourceVersion> version;
    std::weak_ptr<const DecodedAudio> audio;
};

} // namespace cratesnip
