#include "Gapless.h"

#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>

namespace cratesnip
{
namespace
{

// JUCE's MP3 decoder, like other mpg123-style decoders, outputs this many samples before the
// encoder's first one.
constexpr juce::int64 mp3DecoderDelay = 529;

bool readExactly (juce::InputStream& stream, void* destination, int bytes)
{
    return stream.read (destination, bytes) == bytes;
}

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

std::optional<GaplessInfo> readLameTag (juce::InputStream& stream)
{
    // Use the decoder's bounded sync search and retain direct tag reads for free-format headers.
    const auto first = findMp3Start (stream);
    const auto frameStart = first ? std::optional { first->offset } : mp3MetadataEnd (stream);

    // The tag lives in the first frame, a silent one that decoders skip.
    std::array<juce::uint8, 512> frame {};
    if (! frameStart || ! stream.setPosition (*frameStart))
        return {};
    const auto available = static_cast<size_t> (juce::jmax (0, stream.read (frame.data(), static_cast<int> (frame.size()))));
    if (available < 4)
        return {};

    if (frame[0] != 0xff || (frame[1] & 0xe0) != 0xe0 || ((frame[1] >> 1) & 3) != 1)
        return {};

    const auto mpeg1 = ((frame[1] >> 3) & 3) == 3;
    const auto mono = ((frame[3] >> 6) & 3) == 3;
    const auto hasCrc = (frame[1] & 1) == 0;
    size_t position = 4 + (mpeg1 ? (mono ? 17u : 32u) : (mono ? 9u : 17u));

    const auto at = [&] (size_t offset)
    {
        return offset + 8 <= available
               && (std::memcmp (frame.data() + offset, "Xing", 4) == 0
                   || std::memcmp (frame.data() + offset, "Info", 4) == 0);
    };
    if (hasCrc && ! at (position))
        position += 2;
    if (! at (position))
        return {};

    const auto flags = frame[position + 7];
    position += 8;

    std::optional<juce::int64> audioFrames;
    if ((flags & 1) != 0)
    {
        if (position + 4 > available)
            return {};
        audioFrames = static_cast<juce::int64> (frame[position]) << 24 | frame[position + 1] << 16
                    | frame[position + 2] << 8 | frame[position + 3];
    }
    position += (flags & 1) != 0 ? 4u : 0u;
    position += (flags & 2) != 0 ? 4u : 0u;
    position += (flags & 4) != 0 ? 100u : 0u;
    position += (flags & 8) != 0 ? 4u : 0u;

    // The LAME tag starts with the encoder's name, e.g. "LAME3.100" or "Lavc61.3.".
    if (position + 24 > available)
        return {};
    for (size_t i = 0; i < 4; ++i)
        if (! std::isalnum (frame[position + i]))
            return {};

    const auto* delays = frame.data() + position + 21;
    const juce::int64 encoderDelay = (delays[0] << 4) | (delays[1] >> 4);
    const juce::int64 padding = ((delays[1] & 0x0f) << 8) | delays[2];

    // MPEG-1 uses the scanned length. A stale positive Xing count must not override it
    // when we trim the padding. Low-rate streams record 576 samples per audio frame.
    constexpr juce::int64 samplesPerFrame = 576;
    if (! mpeg1 && audioFrames && *audioFrames * samplesPerFrame > encoderDelay + padding)
        return GaplessInfo { encoderDelay + mp3DecoderDelay, *audioFrames * samplesPerFrame - encoderDelay - padding };
    return GaplessInfo { encoderDelay + mp3DecoderDelay, -(encoderDelay + padding) };
}

bool isMpegAudioHeader (juce::uint32 header)
{
    return (header & 0xffe00000) == 0xffe00000 && ((header >> 19) & 3) != 1
           && ((header >> 17) & 3) != 0 && ((header >> 12) & 15) != 15
           && ((header >> 10) & 3) != 3 && (header & 3) != 2;
}

struct Mp3Header
{
    int sampleRate;
    int bytes;
    int samplesPerFrame;
    int xingOffset;
    bool hasCrc;
    bool mono;

    bool isLowRate() const { return samplesPerFrame == 576; }
};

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

bool hasXingHeader (juce::InputStream& stream, juce::int64 start, const Mp3Header& header)
{
    const auto hasTag = [&] (int offset)
    {
        if (offset + 4 > header.bytes || ! stream.setPosition (start + offset))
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

struct Mp4Box
{
    juce::int64 start = 0, contentStart = 0, end = 0;
    std::array<char, 4> type {};

    bool is (const char* name) const { return std::memcmp (type.data(), name, 4) == 0; }
};

// Calls visit for each box between start and end. visit returns false to stop.
void forEachBox (juce::InputStream& stream, juce::int64 start, juce::int64 end,
                 const std::function<bool (const Mp4Box&)>& visit)
{
    for (auto position = start; position + 8 <= end;)
    {
        Mp4Box box;
        box.start = position;
        if (! stream.setPosition (position))
            return;

        auto size = static_cast<juce::int64> (static_cast<juce::uint32> (stream.readIntBigEndian()));
        if (! readExactly (stream, box.type.data(), 4))
            return;

        box.contentStart = position + 8;
        if (size == 1)
        {
            size = stream.readInt64BigEndian();
            box.contentStart += 8;
        }
        else if (size == 0)
        {
            size = end - position;
        }

        if (size < box.contentStart - position || position + size > end)
            return;

        box.end = position + size;
        if (! visit (box))
            return;
        position = box.end;
    }
}

std::optional<Mp4Box> findChild (juce::InputStream& stream, const Mp4Box& parent, const char* name,
                                 juce::int64 skip = 0)
{
    std::optional<Mp4Box> found;
    forEachBox (stream, parent.contentStart + skip, parent.end, [&] (const Mp4Box& box)
    {
        if (box.is (name))
            found = box;
        return ! found;
    });
    return found;
}

std::optional<juce::int64> parseSmpbValue (const juce::String& token)
{
    const auto* begin = token.toRawUTF8();
    const auto* end = begin + token.getNumBytesAsUTF8();
    juce::uint64 value = 0;
    const auto [position, error] = std::from_chars (begin, end, value, 16);
    if (error != std::errc() || position != end
        || value > static_cast<juce::uint64> (std::numeric_limits<juce::int64>::max()))
        return {};

    return static_cast<juce::int64> (value);
}

// iTunes records " 00000000 PPPPPPPP QQQQQQQQ LLLLLLLLLLLLLLLL ..." in hex: priming, padding, length.
std::optional<GaplessInfo> readITunSmpb (juce::InputStream& stream, const Mp4Box& moov)
{
    const auto udta = findChild (stream, moov, "udta");
    const auto meta = udta ? findChild (stream, *udta, "meta") : std::nullopt;
    if (! meta)
        return {};

    // meta is a full box (4 bytes of version and flags) in MP4, a plain one in QuickTime files.
    stream.setPosition (meta->contentStart);
    const auto metaSkip = stream.readIntBigEndian() == 0 ? 4 : 0;
    const auto ilst = findChild (stream, *meta, "ilst", metaSkip);
    if (! ilst)
        return {};

    std::optional<GaplessInfo> info;
    forEachBox (stream, ilst->contentStart, ilst->end, [&] (const Mp4Box& item)
    {
        if (! item.is ("----"))
            return true;

        const auto readText = [&] (const char* name, int headerBytes) -> juce::String
        {
            const auto box = findChild (stream, item, name);
            if (! box || box->end - box->contentStart <= headerBytes || box->end - box->contentStart > 4096)
                return {};
            juce::MemoryBlock text;
            stream.setPosition (box->contentStart + headerBytes);
            stream.readIntoMemoryBlock (text, box->end - box->contentStart - headerBytes);
            return text.toString();
        };

        if (readText ("name", 4) != "iTunSMPB")
            return true;

        auto values = juce::StringArray::fromTokens (readText ("data", 8), " \t\r\n", {});
        values.removeEmptyStrings();
        if (values.size() < 4 || ! parseSmpbValue (values[0]) || ! parseSmpbValue (values[2]))
            return true;

        const auto priming = parseSmpbValue (values[1]);
        const auto length = parseSmpbValue (values[3]);
        if (! priming || ! length)
            return true;

        info = GaplessInfo { *priming, *length };
        return false;
    });
    return info;
}

std::optional<GaplessInfo> readEditList (juce::InputStream& stream, const Mp4Box& moov)
{
    const auto mvhd = findChild (stream, moov, "mvhd");
    if (! mvhd)
        return {};
    stream.setPosition (mvhd->contentStart);
    const auto movieVersion = stream.readByte();
    stream.setPosition (mvhd->contentStart + (movieVersion == 1 ? 20 : 12));
    const auto movieTimescale = static_cast<juce::uint32> (stream.readIntBigEndian());

    std::optional<GaplessInfo> info;
    forEachBox (stream, moov.contentStart, moov.end, [&] (const Mp4Box& trak)
    {
        if (! trak.is ("trak"))
            return true;

        const auto mdia = findChild (stream, trak, "mdia");
        const auto hdlr = mdia ? findChild (stream, *mdia, "hdlr") : std::nullopt;
        const auto mdhd = mdia ? findChild (stream, *mdia, "mdhd") : std::nullopt;
        if (! hdlr || ! mdhd)
            return true;

        std::array<char, 4> handler {};
        stream.setPosition (hdlr->contentStart + 8);
        if (! readExactly (stream, handler.data(), 4) || std::memcmp (handler.data(), "soun", 4) != 0)
            return true;

        stream.setPosition (mdhd->contentStart);
        const auto mediaVersion = stream.readByte();
        stream.setPosition (mdhd->contentStart + (mediaVersion == 1 ? 20 : 12));
        const auto mediaTimescale = static_cast<juce::uint32> (stream.readIntBigEndian());

        const auto edts = findChild (stream, trak, "edts");
        const auto elst = edts ? findChild (stream, *edts, "elst") : std::nullopt;
        if (! elst || movieTimescale == 0 || mediaTimescale == 0)
            return false;

        stream.setPosition (elst->contentStart);
        const auto listVersion = stream.readByte();
        stream.setPosition (elst->contentStart + 4);
        const auto entries = static_cast<juce::uint32> (stream.readIntBigEndian());

        // One edit that plays the track from a later start is how encoders record priming.
        if (entries != 1)
            return false;

        const auto duration = listVersion == 1 ? stream.readInt64BigEndian()
                                               : static_cast<juce::int64> (static_cast<juce::uint32> (stream.readIntBigEndian()));
        const auto mediaTime = listVersion == 1 ? stream.readInt64BigEndian()
                                                : static_cast<juce::int64> (stream.readIntBigEndian());
        if (mediaTime < 0)
            return false;

        // The duration is in the movie's timescale; express both in the track's.
        const auto length = static_cast<juce::int64> (std::llround (static_cast<double> (duration) * mediaTimescale
                                                                    / movieTimescale));
        info = GaplessInfo { mediaTime, duration > 0 ? std::optional (length) : std::nullopt, mediaTimescale };
        return false;
    });
    return info;
}

std::optional<GaplessInfo> readMp4Gapless (juce::InputStream& stream)
{
    const auto length = stream.getTotalLength();
    if (length <= 0)
        return {};

    std::optional<Mp4Box> moov;
    forEachBox (stream, 0, length, [&] (const Mp4Box& box)
    {
        if (box.is ("moov"))
            moov = box;
        return ! moov;
    });
    if (! moov)
        return {};

    if (auto info = readITunSmpb (stream, *moov))
        return info;
    return readEditList (stream, *moov);
}

class TrimmedReader final : public juce::AudioSubsectionReader
{
public:
    TrimmedReader (std::unique_ptr<juce::AudioFormatReader> reader, juce::int64 start, juce::int64 length)
        : AudioSubsectionReader (reader.get(), start, length, true), source (reader.release())
    {
    }

    juce::AudioChannelSet getChannelLayout() override { return source->getChannelLayout(); }

private:
    juce::AudioFormatReader* source; // Owned and deleted by the base class.
};

} // namespace

std::optional<GaplessInfo> readGaplessInfo (juce::InputStream& stream, const juce::File& file)
{
    if (file.hasFileExtension ("mp3"))
        return readLameTag (stream);
    if (file.hasFileExtension ("m4a;mp4"))
        return readMp4Gapless (stream);
    return {};
}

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
        if (! header || header->sampleRate != sampleRate || header->bytes > end - position)
            continue;

        // Audio data can resemble a header, so require another frame or the end after it.
        const auto next = position + header->bytes;
        if (next == end)
            return position;
        if (const auto following = readMp3Header (stream, next); following && following->sampleRate == sampleRate)
            return position;
    }
    return {};
}

std::optional<Mp3FrameCount> scanMp3Frames (juce::InputStream& source, juce::int64 firstFrame,
                                           const std::atomic_bool* cancelled, Mp3FrameIndex* index,
                                           std::optional<juce::int64>* truncatedAt = nullptr)
{
    juce::BufferedInputStream stream (source, 65536);
    const auto end = stream.getTotalLength();
    if (firstFrame < 0 || firstFrame >= end)
        return {};

    const auto first = readMp3Header (stream, firstFrame);
    if (! first || first->bytes > end - firstFrame || (index != nullptr && first->isLowRate()))
        return {};

    const auto tagged = hasXingHeader (stream, firstFrame, *first);
    // Xing/Info is a metadata packet and contributes no decoded audio frames.
    const auto audioStart = tagged ? firstFrame + first->bytes : firstFrame;
    bool skipDamage = false;
    if (tagged && ! first->isLowRate())
    {
        // The native reader finds the tag without a CRC shift and skips its unpadded size.
        if (index != nullptr)
        {
            // Leave unusual tag frames with the existing decode path.
            if (first->hasCrc || ! stream.setPosition (firstFrame + 2) || (stream.readByte() & 2) != 0)
                return {};
        }
        else
        {
            auto unshifted = *first;
            unshifted.hasCrc = false;
            if (! hasXingHeader (stream, firstFrame, unshifted)
                || hasUsableXingCount (stream, firstFrame, *first, end - audioStart))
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
            && header->bytes > end - position)
            *truncatedAt = samples;

        if (! header || header->sampleRate != first->sampleRate || header->bytes > end - position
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
        position += header->bytes;
        samples += first->samplesPerFrame;
    }

    if (samples == 0)
        return {};
    // Do not replace the native length with a partial count after a discontinuity.
    if (! first->isLowRate() && ! skipDamage && position != end && position != tagStart)
        return {};
    return Mp3FrameCount { { audioStart, position }, samples, first->sampleRate };
}

class PrimedMp3Stream final : public juce::InputStream
{
public:
    PrimedMp3Stream (juce::InputStream& input, std::vector<juce::uint8> silentFrame,
                      juce::Range<juce::int64> audioBytes)
        : source (input), prefix (std::move (silentFrame)), audio (audioBytes)
    {
    }

    juce::int64 getTotalLength() override { return static_cast<juce::int64> (prefix.size()) + audio.getLength(); }
    juce::int64 getPosition() override { return position; }
    bool isExhausted() override { return position >= getTotalLength(); }

    bool setPosition (juce::int64 newPosition) override
    {
        if (newPosition < 0 || newPosition > getTotalLength())
            return false;
        position = newPosition;
        return true;
    }

    int read (void* destination, int maxBytes) override
    {
        const auto bytes = static_cast<int> (juce::jmin (static_cast<juce::int64> (maxBytes), getTotalLength() - position));
        if (bytes <= 0)
            return 0;

        const auto prefixSize = static_cast<juce::int64> (prefix.size());
        const auto prefixBytes = static_cast<int> (juce::jlimit (juce::int64 { 0 }, static_cast<juce::int64> (bytes),
                                                                prefixSize - position));
        auto* output = static_cast<juce::uint8*> (destination);
        if (prefixBytes > 0)
        {
            std::memcpy (output, prefix.data() + static_cast<size_t> (position), static_cast<size_t> (prefixBytes));
            position += prefixBytes;
        }

        if (prefixBytes == bytes || ! source.setPosition (audio.getStart() + (position - prefixSize)))
            return prefixBytes;

        const auto fromSource = juce::jmax (0, source.read (output + prefixBytes, bytes - prefixBytes));
        position += fromSource;
        return prefixBytes + fromSource;
    }

private:
    juce::InputStream& source;
    const std::vector<juce::uint8> prefix;
    const juce::Range<juce::int64> audio;
    juce::int64 position = 0;
};

enum class ReservoirFill { complete, tooFewFrames, failed };

ReservoirFill fillMp3Reservoir (juce::InputStream& source, const std::vector<juce::int64>& offsets,
                        size_t frame, juce::uint8* destination, int remaining)
{
    while (remaining > 0 && frame > 0)
    {
        const auto end = offsets[frame];
        const auto start = offsets[--frame];
        const auto header = readMp3Header (source, start);
        if (! header || header->bytes != end - start)
            return ReservoirFill::failed;

        // Headers, side information, and CRCs do not contribute to the bit reservoir.
        const auto available = header->bytes - header->xingOffset - (header->hasCrc ? 2 : 0);
        if (available <= 0)
            return ReservoirFill::failed;

        const auto copies = juce::jmin (available, remaining);
        destination -= copies;
        if (! source.setPosition (end - copies) || ! readExactly (source, destination, copies))
            return ReservoirFill::failed;
        remaining -= copies;
    }
    return remaining == 0 ? ReservoirFill::complete : ReservoirFill::tooFewFrames;
}

std::optional<PrimedMp3Reader> createMp3WindowReader (juce::AudioFormat& format,
                                                       std::unique_ptr<juce::InputStream> input,
                                                       const Mp3Header& header, juce::int64 rawStart,
                                                       juce::int64 totalSamples)
{
    auto reader = std::unique_ptr<juce::AudioFormatReader> (format.createReaderFor (input.get(), false));
    if (reader == nullptr)
        return {};
    input.release();
    if (reader->sampleRate != header.sampleRate || reader->numChannels != (header.mono ? 1u : 2u))
        return {};

    reader->lengthInSamples = totalSamples - rawStart;
    return PrimedMp3Reader { std::move (reader), rawStart };
}

} // namespace

std::optional<Mp3FrameCount> countMp3Frames (juce::InputStream& source, juce::int64 firstFrame,
                                            const std::atomic_bool* cancelled)
{
    return scanMp3Frames (source, firstFrame, cancelled, nullptr);
}

std::optional<Mp3FrameIndex> indexStandardMp3Frames (juce::InputStream& source, juce::int64 firstFrame,
                                                    const std::atomic_bool* cancelled,
                                                    std::optional<juce::int64>* truncatedAt)
{
    if (truncatedAt != nullptr)
        truncatedAt->reset();
    Mp3FrameIndex index {};
    if (const auto audio = scanMp3Frames (source, firstFrame, cancelled, &index, truncatedAt))
    {
        index.audio = *audio;
        return index;
    }
    return {};
}

std::optional<PrimedMp3Reader> openPrimedMp3Reader (juce::AudioFormat& format, juce::InputStream& source,
                                                   const Mp3FrameIndex& index, juce::int64 rawCutStart)
{
    constexpr int samplesPerFrame = 1152;
    constexpr int reservoirBytes = 511;
    constexpr int warmupFrames = 4;
    const auto cutFrame = rawCutStart / samplesPerFrame;
    if (rawCutStart < 0 || rawCutStart >= index.audio.samples)
        return {};

    // A cut near zero can use a fresh forward decode of the original stream.
    const auto decodeFromStart = [&]() -> std::optional<PrimedMp3Reader>
    {
        const auto header = readMp3Header (source, index.audio.bytes.getStart());
        if (! header)
            return {};
        // Start at the first audio packet so JUCE never reads an absent Xing count.
        const auto bytes = index.audio.bytes;
        auto input = std::make_unique<juce::SubregionStream> (&source, bytes.getStart(), bytes.getLength(), false);
        return createMp3WindowReader (format, std::move (input), *header, 0, index.audio.samples);
    };
    if (cutFrame <= warmupFrames)
        return decodeFromStart();

    // The silent predecessor advances JUCE's synthesis ring once. Pick the same
    // ring phase as a continuous decode and warm up with four genuine frames.
    const auto anchor = 1 + (cutFrame - warmupFrames - 1) / 4 * 4;
    if (static_cast<juce::uint64> (anchor) >= index.offsets.size())
        return {};
    const auto frame = static_cast<size_t> (anchor);
    const auto offset = index.offsets[frame];
    if (! source.setPosition (offset))
        return {};
    const auto rawHeader = static_cast<juce::uint32> (source.readIntBigEndian());

    // Keep version, rate and channels. Use the maximum bitrate with no CRC
    // or padding; zero side information emits silence and loads the payload.
    const auto silentHeader = (rawHeader & ~(0xf000u | 0x0200u)) | 0xe000u | 0x10000u;
    const auto header = parseMp3Header (silentHeader);
    if (! header || header->isLowRate() || header->sampleRate != index.audio.sampleRate
        || header->bytes - header->xingOffset < reservoirBytes)
        return {};

    std::vector<juce::uint8> prefix (static_cast<size_t> (header->bytes));
    for (size_t i = 0; i < 4; ++i)
        prefix[i] = static_cast<juce::uint8> (silentHeader >> (24u - 8u * i));
    const auto filled = fillMp3Reservoir (source, index.offsets, frame, prefix.data() + prefix.size(), reservoirBytes);
    if (filled == ReservoirFill::tooFewFrames)
        return decodeFromStart(); // Only the first few frames of a low-bitrate file precede the anchor.
    if (filled != ReservoirFill::complete)
        return {};

    const auto audioBytes = juce::Range<juce::int64> (offset, index.audio.bytes.getEnd());
    if (audioBytes.getLength() > std::numeric_limits<juce::int64>::max() - header->bytes)
        return {};
    auto input = std::make_unique<PrimedMp3Stream> (source, std::move (prefix), audioBytes);
    const auto rawStart = (anchor - 1) * samplesPerFrame;
    return createMp3WindowReader (format, std::move (input), *header, rawStart, index.audio.samples);
}

namespace
{

#if JUCE_USE_MP3AUDIOFORMAT
class RandomAccessMp3Reader final : public juce::AudioFormatReader
{
public:
    RandomAccessMp3Reader (std::unique_ptr<juce::InputStream> source, std::shared_ptr<const Mp3FrameIndex> frames,
                           unsigned channels)
        : AudioFormatReader (nullptr, juce::MP3AudioFormat().getFormatName()),
          file (std::move (source)), index (std::move (frames))
    {
        sampleRate = index->audio.sampleRate;
        numChannels = channels;
        lengthInSamples = index->audio.samples;
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples (int* const* destination, int destinationChannels, int offset,
                      juce::int64 start, int count) override
    {
        clearSamplesBeyondAvailableLength (destination, destinationChannels, offset, start, count, lengthInSamples);
        if (count <= 0)
            return true;

        if ((decoder == nullptr || start != position) && ! startAt (start))
            return false;

        // Keep the decoder's positions sequential so JUCE never seeks.
        if (! decoder->readSamples (destination, destinationChannels, offset, start - decoderStart, count))
        {
            decoder.reset();
            return false;
        }
        position = start + count;
        return true;
    }

    using juce::AudioFormatReader::readMaxLevels;

    void readMaxLevels (juce::int64 start, juce::int64 count, juce::Range<float>* levels, int channels) override
    {
        if (count != 1 || start < 0 || start >= lengthInSamples || channels < 1 || channels > static_cast<int> (numChannels))
            return AudioFormatReader::readMaxLevels (start, count, levels, channels);

        // Several pixels can cover the same sample at high zoom. Keep the decoder moving forward.
        if (start != cachedFrame)
        {
            float* outputs[] { &cachedSample[0], &cachedSample[1] };
            cachedFrame = -1;
            if (! read (outputs, static_cast<int> (numChannels), start, 1))
            {
                for (int i = 0; i < channels; ++i)
                    levels[i] = {};
                return;
            }
            cachedFrame = start;
        }

        for (int i = 0; i < channels; ++i)
        {
            const auto value = cachedSample[static_cast<size_t> (i)];
            levels[i] = { value, value };
        }
    }

private:
    juce::int64 cachedFrame = -1;
    std::array<float, 2> cachedSample {};

    bool startAt (juce::int64 start)
    {
        decoder.reset();
        auto primed = openPrimedMp3Reader (format, *file, *index, start);
        if (! primed || primed->rawStart > start)
            return false;

        decoder = std::move (primed->reader);
        decoderStart = position = primed->rawStart;

        // Decode the preroll from the decoder's position zero and discard it.
        juce::AudioBuffer<float> scratch (static_cast<int> (numChannels), 4096);
        while (position < start)
        {
            const auto count = static_cast<int> (juce::jmin (start - position, static_cast<juce::int64> (scratch.getNumSamples())));
            if (! decoder->readSamples (reinterpret_cast<int* const*> (scratch.getArrayOfWritePointers()),
                                        static_cast<int> (numChannels), 0, position - decoderStart, count))
            {
                decoder.reset();
                return false;
            }
            position += count;
        }
        return true;
    }

    juce::MP3AudioFormat format;
    std::unique_ptr<juce::InputStream> file;
    const std::shared_ptr<const Mp3FrameIndex> index;
    std::unique_ptr<juce::AudioFormatReader> decoder;
    juce::int64 decoderStart = 0; // Raw position of the decoder's first sample.
    juce::int64 position = 0;     // Raw position the decoder delivers next.
};
#endif

} // namespace

std::unique_ptr<juce::AudioFormatReader> openRandomAccessMp3Reader (std::unique_ptr<juce::InputStream>& source,
                                                                   std::shared_ptr<const Mp3FrameIndex> index)
{
   #if JUCE_USE_MP3AUDIOFORMAT
    if (source == nullptr || index == nullptr || index->offsets.empty() || index->audio.samples <= 0)
        return {};
    const auto header = readMp3Header (*source, index->offsets.front());
    if (! header || header->isLowRate() || header->sampleRate != index->audio.sampleRate)
        return {};
    return std::make_unique<RandomAccessMp3Reader> (std::move (source), std::move (index), header->mono ? 1u : 2u);
   #else
    juce::ignoreUnused (source, index);
    return {};
   #endif
}

juce::Range<juce::int64> realAudioRange (const juce::AudioFormatReader& reader,
                                        const std::optional<GaplessInfo>& info)
{
    const juce::Range<juce::int64> full { 0, juce::jmax (juce::int64 { 0 }, reader.lengthInSamples) };
    if (! info || reader.sampleRate <= 0 || full.isEmpty())
        return full;

    const auto toDecoded = [&] (juce::int64 value)
    {
        return info->timescale == 0 ? value
                                    : static_cast<juce::int64> (std::llround (static_cast<double> (value)
                                                                              * reader.sampleRate / info->timescale));
    };

    const auto skip = toDecoded (info->skipFrames);
    if (! full.contains (skip))
        return full;

    const auto available = full.getEnd() - skip;
    auto length = available;
    if (info->lengthFrames)
    {
        // A negative length is relative to the decoded length (MP3's padding is recorded that way).
        const auto recorded = *info->lengthFrames < 0 ? full.getEnd() + *info->lengthFrames
                                                      : toDecoded (*info->lengthFrames);
        if (recorded > 0)
            length = juce::jmin (available, recorded);
    }

    return { skip, skip + length };
}

std::unique_ptr<juce::AudioFormatReader> trimToRealAudio (std::unique_ptr<juce::AudioFormatReader> reader,
                                                         const std::optional<GaplessInfo>& info)
{
    if (reader == nullptr)
        return {};

    const auto range = realAudioRange (*reader, info);
    if (range.isEmpty() || (range.getStart() == 0 && range.getLength() == reader->lengthInSamples))
        return reader;

    return std::make_unique<TrimmedReader> (std::move (reader), range.getStart(), range.getLength());
}

} // namespace cratesnip
