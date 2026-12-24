#include "Mp3Frames.h"

#include <array>
#include <cstring>

namespace cratesnip
{

std::optional<juce::int64> mp3MetadataEnd (juce::InputStream& stream)
{
    std::array<juce::uint8, 10> id3 {};
    if (! stream.setPosition (0) || ! readExactly (stream, id3.data(), static_cast<int> (id3.size())))
        return {};

    juce::int64 frameStart = 0;
    if (id3[0] == 'I' && id3[1] == 'D' && id3[2] == '3')
    {
        frameStart = 10 + ((id3[6] & 0x7f) << 21 | (id3[7] & 0x7f) << 14 | (id3[8] & 0x7f) << 7 | (id3[9] & 0x7f));
        if ((id3[5] & 0x10) != 0)
            frameStart += 10;
    }

    return frameStart;
}

namespace
{

bool isMpegAudioHeader (juce::uint32 header)
{
    return (header & 0xffe00000) == 0xffe00000 && ((header >> 19) & 3) != 1
           && ((header >> 17) & 3) != 0 && ((header >> 12) & 15) != 15
           && ((header >> 10) & 3) != 3 && (header & 3) != 2;
}

} // namespace

std::optional<Mp3Header> parseMp3Header (juce::uint32 header)
{
    if (! isMpegAudioHeader (header) || ((header >> 17) & 3) != 1)
        return {};

    const auto version = (header >> 19) & 3;
    const auto mpeg1 = version == 3;
    constexpr std::array standardBitrates { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 };
    constexpr std::array lowBitrates { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 };
    constexpr std::array rates { 44100, 48000, 32000 };
    const auto bitrate = (mpeg1 ? standardBitrates : lowBitrates)[(header >> 12) & 15];
    if (bitrate == 0)
        return {}; // Free-format headers don't specify a frame size.

    const auto rate = rates[(header >> 10) & 3] / (mpeg1 ? 1 : (version == 2 ? 2 : 4));
    const auto padding = static_cast<int> ((header >> 9) & 1);
    const auto mono = ((header >> 6) & 3) == 3;
    const auto samples = mpeg1 ? 1152 : 576;
    const auto bytes = (samples / 8 * 1000 * bitrate) / rate + padding;
    const auto sideInfoBytes = mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17);
    return Mp3Header { rate, bytes, samples, 4 + sideInfoBytes, (header & (1u << 16)) == 0, mono };
}

std::optional<Mp3Header> readMp3Header (juce::InputStream& stream, juce::int64 offset)
{
    if (! stream.setPosition (offset))
        return {};
    return parseMp3Header (static_cast<juce::uint32> (stream.readIntBigEndian()));
}

namespace
{

bool hasXingHeader (juce::InputStream& stream, juce::int64 start, const Mp3Header& header)
{
    const auto hasTag = [&] (int offset)
    {
        if (offset + 4 > header.frameBytes || ! stream.setPosition (start + offset))
            return false;

        std::array<char, 4> tag {};
        return readExactly (stream, tag.data(), 4)
               && (std::memcmp (tag.data(), "Xing", 4) == 0 || std::memcmp (tag.data(), "Info", 4) == 0);
    };
    return hasTag (header.xingOffset) || (header.hasCrc && hasTag (header.xingOffset + 2));
}

// Whether the native reader can take its length from the first frame's Xing/Info header. It reads the frame
// count without checking the flag that says one is present.
bool hasUsableXingCount (juce::InputStream& stream, juce::int64 start, const Mp3Header& header, juce::int64 audioBytes)
{
    if (! stream.setPosition (start + header.xingOffset + 4))
        return false;

    const auto flags = static_cast<juce::uint32> (stream.readIntBigEndian());
    const auto frames = static_cast<juce::int64> (static_cast<juce::uint32> (stream.readIntBigEndian()));
    constexpr int lowestBitrate = 32000;
    const auto smallestFrame = header.samplesPerFrame / 8 * lowestBitrate / header.sampleRate;
    return (flags & 1) != 0 && frames > 0 && frames <= audioBytes / smallestFrame;
}

std::optional<juce::int64> apeTagStart (juce::InputStream& stream, juce::int64 audioStart, juce::int64 end)
{
    constexpr int tagBlockBytes = 32;
    constexpr juce::uint32 containsHeader = 0x80000000u;
    constexpr juce::uint32 lacksFooter = 0x40000000u;
    constexpr juce::uint32 isHeader = 0x20000000u;

    std::array<juce::uint8, tagBlockBytes> footer {};
    if (end - audioStart < tagBlockBytes || ! stream.setPosition (end - tagBlockBytes)
        || ! readExactly (stream, footer.data(), tagBlockBytes) || std::memcmp (footer.data(), "APETAGEX", 8) != 0)
        return {};

    const auto version = juce::ByteOrder::littleEndianInt (footer.data() + 8);
    const auto size = static_cast<juce::int64> (juce::ByteOrder::littleEndianInt (footer.data() + 12));
    const auto flags = juce::ByteOrder::littleEndianInt (footer.data() + 20);
    const auto hasHeader = (flags & containsHeader) != 0;
    // The recorded size includes the items and footer. A header adds 32 bytes.
    const auto bytes = size + (hasHeader ? tagBlockBytes : 0);
    if (version != 2000 || (flags & (lacksFooter | isHeader)) != 0
        || size < tagBlockBytes || bytes > end - audioStart)
        return {};

    const auto start = end - bytes;
    if (hasHeader)
    {
        std::array<juce::uint8, tagBlockBytes> header {};
        if (! stream.setPosition (start) || ! readExactly (stream, header.data(), tagBlockBytes)
            || std::memcmp (header.data(), footer.data(), 20) != 0
            || juce::ByteOrder::littleEndianInt (header.data() + 20) != (flags | isHeader))
            return {};
    }

    return start;
}

juce::int64 trailingTagsStart (juce::InputStream& stream, juce::int64 audioStart, juce::int64 end)
{
    auto id3Start = end;
    constexpr juce::int64 id3v1Bytes = 128;
    std::array<char, 3> id3 {};
    if (end - audioStart >= id3v1Bytes && stream.setPosition (end - id3v1Bytes)
        && readExactly (stream, id3.data(), 3) && std::memcmp (id3.data(), "TAG", 3) == 0)
        id3Start -= id3v1Bytes;

    if (const auto ape = apeTagStart (stream, audioStart, id3Start))
        return *ape;

    // APE item data can happen to contain "TAG" 128 bytes from the physical end.
    if (id3Start != end)
        if (const auto ape = apeTagStart (stream, audioStart, end))
            return *ape;

    return id3Start;
}

} // namespace

std::optional<Mp3Start> findMp3Start (juce::InputStream& source)
{
    const auto start = mp3MetadataEnd (source);
    if (! start || ! source.setPosition (*start))
        return {};

    const auto locate = [] (juce::uint32 header, juce::int64 position) -> std::optional<Mp3Start>
    {
        if (const auto frame = parseMp3Header (header))
            return Mp3Start { position, frame->isLowRate() };
        return {};
    };

    const auto firstHeader = static_cast<juce::uint32> (source.readIntBigEndian());
    if (isMpegAudioHeader (firstHeader))
        return locate (firstHeader, *start);

    // Match the reader's bounded sync search for files with junk before the first frame.
    juce::BufferedInputStream stream (source, 32768);
    const auto end = juce::jmin (stream.getTotalLength() - 4, *start + 32768);
    for (auto position = *start + 1; position <= end; ++position)
    {
        if (! stream.setPosition (position))
            break;
        const auto header = static_cast<juce::uint32> (stream.readIntBigEndian());
        if (isMpegAudioHeader (header))
            return locate (header, position);
    }

    return {};
}

namespace
{

// Finds where the frames resume after damage, within the native reader's search distance.
std::optional<juce::int64> findNextMp3Frame (juce::InputStream& stream, juce::int64 position, juce::int64 end, int sampleRate)
{
    const auto last = juce::jmin (end - 4, position + 32768);
    while (++position <= last)
    {
        const auto header = readMp3Header (stream, position);
        if (! header || header->sampleRate != sampleRate || header->frameBytes > end - position)
            continue;

        // Audio data can resemble a header, so require another frame or the end after it.
        const auto next = position + header->frameBytes;
        if (next == end)
            return position;
        if (const auto following = readMp3Header (stream, next); following && following->sampleRate == sampleRate)
            return position;
    }
    return {};
}

std::optional<Mp3FrameCount> scanMp3Frames (juce::InputStream& source, juce::int64 firstFrameByteOffset,
                                           const std::atomic_bool* cancelled, Mp3FrameIndex* index,
                                           std::optional<juce::int64>* truncatedAt = nullptr)
{
    juce::BufferedInputStream stream (source, 65536);
    const auto end = stream.getTotalLength();
    if (firstFrameByteOffset < 0 || firstFrameByteOffset >= end)
        return {};

    const auto first = readMp3Header (stream, firstFrameByteOffset);
    if (! first || first->frameBytes > end - firstFrameByteOffset || (index != nullptr && first->isLowRate()))
        return {};

    const auto tagged = hasXingHeader (stream, firstFrameByteOffset, *first);
    // Xing/Info is a metadata packet and contributes no decoded audio frames.
    const auto audioStart = tagged ? firstFrameByteOffset + first->frameBytes : firstFrameByteOffset;
    bool skipDamage = false;
    if (tagged && ! first->isLowRate())
    {
        // The native reader finds the tag without a CRC shift and skips its unpadded size.
        if (index != nullptr)
        {
            // Leave unusual tag frames with the existing decode path.
            if (first->hasCrc || ! stream.setPosition (firstFrameByteOffset + 2) || (stream.readByte() & 2) != 0)
                return {};
        }
        else
        {
            auto unshifted = *first;
            unshifted.hasCrc = false;
            if (! hasXingHeader (stream, firstFrameByteOffset, unshifted)
                || hasUsableXingCount (stream, firstFrameByteOffset, *first, end - audioStart))
                return {};
            skipDamage = true;
        }
    }

    const auto tagStart = first->isLowRate() ? end : trailingTagsStart (stream, audioStart, end);
    auto position = audioStart;
    juce::int64 samples = 0;
    // Stop at a tag boundary only when the frame scan lands on it.
    while (position <= end - 4 && position != tagStart)
    {
        if (cancelled != nullptr && cancelled->load())
            return {};
        const auto header = readMp3Header (stream, position);
        // A decoder can return a full block for a final frame whose payload is missing.
        // Retain the end of the complete prefix even when the file cannot be indexed.
        if (truncatedAt != nullptr && header && header->sampleRate == first->sampleRate
            && header->frameBytes > end - position)
            *truncatedAt = samples;

        if (! header || header->sampleRate != first->sampleRate || header->frameBytes > end - position
            || (! first->isLowRate() && ! skipDamage && header->mono != first->mono))
        {
            const auto resumed = skipDamage ? findNextMp3Frame (stream, position, tagStart, first->sampleRate) : std::nullopt;
            if (! resumed)
                break;
            position = *resumed;
            continue;
        }

        if (index != nullptr)
        {
            if (index->offsets.empty())
            {
                // A partial stream can begin with a missing reservoir. Then JUCE's first PCM frame
                // need not correspond to the first compressed frame, so the index cannot map it.
                std::array<juce::uint8, 2> sideInfo {};
                if (! stream.setPosition (position + (header->hasCrc ? 6 : 4))
                    || ! readExactly (stream, sideInfo.data(), static_cast<int> (sideInfo.size()))
                    || sideInfo[0] != 0 || (sideInfo[1] & 0x80) != 0)
                    return {};
            }
            index->offsets.push_back (position);
        }
        position += header->frameBytes;
        samples += first->samplesPerFrame;
    }

    if (samples == 0)
        return {};
    // Do not replace the native length with a partial count after a discontinuity.
    if (! first->isLowRate() && ! skipDamage && position != end && position != tagStart)
        return {};
    return Mp3FrameCount { { audioStart, position }, samples, first->sampleRate };
}

} // namespace

std::optional<Mp3FrameCount> countMp3Frames (juce::InputStream& source, juce::int64 firstFrameByteOffset,
                                            const std::atomic_bool* cancelled)
{
    return scanMp3Frames (source, firstFrameByteOffset, cancelled, nullptr);
}

std::optional<Mp3FrameIndex> indexStandardMp3Frames (juce::InputStream& source, juce::int64 firstFrameByteOffset,
                                                    const std::atomic_bool* cancelled,
                                                    std::optional<juce::int64>* truncatedAt)
{
    if (truncatedAt != nullptr)
        truncatedAt->reset();
    Mp3FrameIndex index {};
    if (const auto audio = scanMp3Frames (source, firstFrameByteOffset, cancelled, &index, truncatedAt))
    {
        index.audio = *audio;
        return index;
    }
    return {};
}

} // namespace cratesnip
