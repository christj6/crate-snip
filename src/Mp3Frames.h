#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <optional>
#include <vector>

namespace cratesnip
{

struct Mp3Header
{
    int sampleRate;
    int frameBytes;
    int samplesPerFrame;
    int xingOffset;
    bool hasCrc;
    bool mono;

    bool isLowRate() const { return samplesPerFrame == 576; }
};

std::optional<Mp3Header> parseMp3Header (juce::uint32 header);
std::optional<Mp3Header> readMp3Header (juce::InputStream&, juce::int64 offset);

/** Where the audio can start, after any ID3v2 tag. */
std::optional<juce::int64> mp3MetadataEnd (juce::InputStream&);

inline bool readExactly (juce::InputStream& stream, void* destination, int bytes)
{
    return stream.read (destination, bytes) == bytes;
}

struct Mp3Start
{
    juce::int64 offset;
    bool lowRate;
};

struct Mp3FrameCount
{
    juce::Range<juce::int64> bytes;
    juce::int64 samples;
    int sampleRate;
};

/** Locates the first Layer III frame and distinguishes MPEG-1 from MPEG-2/2.5. */
std::optional<Mp3Start> findMp3Start (juce::InputStream&);

/** Counts complete audio frames. Returns nothing for an MPEG-1 file whose Xing/Info header holds a
    plausible frame count, where the native reader's length applies. When that count is missing, zero or
    impossible, the native length is meaningless, so this counts past any damage instead.
*/
std::optional<Mp3FrameCount> countMp3Frames (juce::InputStream&, juce::int64 firstFrameByteOffset,
                                            const std::atomic_bool* cancelled);

struct Mp3FrameIndex
{
    Mp3FrameCount audio;
    std::vector<juce::int64> offsets;
};

/** Indexes complete standard-rate Layer III streams, including streams with Xing/Info tags.
    If the last frame is incomplete, truncatedAt receives the raw sample count before it.
*/
std::optional<Mp3FrameIndex> indexStandardMp3Frames (juce::InputStream&, juce::int64 firstFrameByteOffset,
                                                    const std::atomic_bool* cancelled,
                                                    std::optional<juce::int64>* truncatedAt = nullptr);

} // namespace cratesnip
