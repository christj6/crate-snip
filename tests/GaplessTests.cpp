#include "Gapless.h"
#include "Mp3Reader.h"

#include <cstring>
#include <functional>
#include <iostream>

namespace
{

juce::MemoryBlock bigEndian (juce::uint64 value, int bytes)
{
    juce::MemoryBlock block;
    for (int i = bytes - 1; i >= 0; --i)
    {
        const auto byte = static_cast<char> ((value >> (8 * i)) & 0xff);
        block.append (&byte, 1);
    }
    return block;
}

juce::MemoryBlock join (std::initializer_list<juce::MemoryBlock> parts)
{
    juce::MemoryBlock block;
    for (const auto& part : parts)
        block.append (part.getData(), part.getSize());
    return block;
}

juce::MemoryBlock text (const juce::String& value)
{
    return { value.toRawUTF8(), value.getNumBytesAsUTF8() };
}

juce::MemoryBlock box (const char* type, const juce::MemoryBlock& content)
{
    return join ({ bigEndian (content.getSize() + 8, 4), text (type), content });
}

juce::MemoryBlock fullBoxHeader() { return bigEndian (0, 4); }

// A sound track whose edit list starts the media at mediaTime and plays for duration (in the
// movie's 1000-per-second timescale).
juce::MemoryBlock soundTrack (juce::uint32 mediaTimescale, juce::int64 mediaTime, juce::uint32 duration)
{
    const auto hdlr = box ("hdlr", join ({ fullBoxHeader(), bigEndian (0, 4), text ("soun"), bigEndian (0, 12), text ("\0") }));
    const auto mdhd = box ("mdhd", join ({ fullBoxHeader(), bigEndian (0, 8), bigEndian (mediaTimescale, 4), bigEndian (0, 8) }));
    const auto elst = box ("elst", join ({ fullBoxHeader(), bigEndian (1, 4), bigEndian (duration, 4),
                                           bigEndian (static_cast<juce::uint64> (mediaTime), 4), bigEndian (0x10000, 4) }));
    return box ("trak", join ({ box ("edts", elst), box ("mdia", join ({ hdlr, mdhd })) }));
}

juce::MemoryBlock movie (const juce::MemoryBlock& contents)
{
    const auto mvhd = box ("mvhd", join ({ fullBoxHeader(), bigEndian (0, 8), bigEndian (1000, 4), bigEndian (0, 84) }));
    return join ({ box ("ftyp", text ("M4A ")), box ("mdat", bigEndian (0, 16)), box ("moov", join ({ mvhd, contents })) });
}

juce::MemoryBlock iTunSmpb (const juce::String& value)
{
    const auto item = box ("----", join ({ box ("mean", join ({ fullBoxHeader(), text ("com.apple.iTunes") })),
                                           box ("name", join ({ fullBoxHeader(), text ("iTunSMPB") })),
                                           box ("data", join ({ bigEndian (1, 4), bigEndian (0, 4), text (value) })) }));
    return box ("udta", box ("meta", join ({ fullBoxHeader(), box ("hdlr", bigEndian (0, 25)), box ("ilst", item) })));
}

// A Layer III stereo frame header (MPEG-1, or MPEG-2 for 22.05 and 24 kHz), its side info, then a
// Xing header, optionally with the frame count, and a LAME tag recording the encoder delay and padding.
juce::MemoryBlock mp3WithLameTag (int delay, int padding, bool mpeg2 = false, std::optional<juce::uint32> frames = {})
{
    juce::MemoryBlock frame (512, true);
    auto* bytes = static_cast<juce::uint8*> (frame.getData());
    bytes[0] = 0xff;
    bytes[1] = mpeg2 ? 0xf3 : 0xfb;
    bytes[2] = 0x90;
    bytes[3] = 0x00;
    const auto xing = mpeg2 ? 21 : 36;
    std::memcpy (bytes + xing, "Info", 4);
    auto lame = bytes + xing + 8;
    if (frames)
    {
        bytes[xing + 7] = 1;
        for (int i = 0; i < 4; ++i)
            lame[i] = static_cast<juce::uint8> (*frames >> (24 - 8 * i));
        lame += 4;
    }
    std::memcpy (lame, "LAME3.100", 9);
    lame[21] = static_cast<juce::uint8> (delay >> 4);
    lame[22] = static_cast<juce::uint8> (((delay & 0x0f) << 4) | (padding >> 8));
    lame[23] = static_cast<juce::uint8> (padding & 0xff);

    const auto id3 = join ({ text ("ID3"), bigEndian (0x0400, 2), bigEndian (0, 1), bigEndian (16, 4), bigEndian (0, 16) });
    return join ({ id3, frame });
}

class SilentReader final : public juce::AudioFormatReader
{
public:
    SilentReader (double rate, juce::int64 frames) : AudioFormatReader (nullptr, "Silent")
    {
        sampleRate = rate;
        lengthInSamples = frames;
        numChannels = 2;
    }

    bool readSamples (int* const*, int, int, juce::int64, int) override { return true; }
};


// MPEG audio frame headers for the frame scanner. Each frame is the header followed by zeros.
constexpr juce::uint32 mpeg1Stereo = 0xfffb9000;       // 44.1 kHz, 128 kbps: 417 bytes.
constexpr juce::uint32 mpeg1StereoPadded = 0xfffb9200; // The same with the padding bit: 418 bytes.
constexpr juce::uint32 mpeg1Mono = 0xfffb90c0;         // 44.1 kHz, 128 kbps, mono: 417 bytes.
constexpr juce::uint32 mpeg1At48k = 0xfffb9400;        // 48 kHz, 128 kbps: 384 bytes.
constexpr juce::uint32 mpeg2Stereo = 0xfff39000;       // 22.05 kHz, 80 kbps: 261 bytes.
constexpr juce::uint32 mpeg2Mono = 0xfff390c0;         // 22.05 kHz, 80 kbps, mono: 261 bytes.
constexpr juce::uint32 mpeg1LowBitrate = 0xfffb1000;   // 44.1 kHz, 32 kbps: 104 bytes.
constexpr juce::uint32 layer2Stereo = 0xfffd9000;      // MPEG-1 Layer II.

int frameBytes (juce::uint32 header)
{
    switch (header)
    {
        case mpeg1StereoPadded: return 418;
        case mpeg1At48k:        return 384;
        case mpeg1LowBitrate:   return 104;
        case mpeg2Stereo:
        case mpeg2Mono:         return 261;
        default:                return 417;
    }
}

juce::MemoryBlock mpegFrame (juce::uint32 header, bool xing = false, std::optional<juce::uint32> xingFrames = {})
{
    juce::MemoryBlock frame (static_cast<size_t> (frameBytes (header)), true);
    auto* bytes = static_cast<juce::uint8*> (frame.getData());
    for (int i = 0; i < 4; ++i)
        bytes[i] = static_cast<juce::uint8> (header >> (24 - 8 * i));
    if (xing)
    {
        const auto mpeg1 = ((header >> 19) & 3) == 3;
        const auto mono = ((header >> 6) & 3) == 3;
        auto* tag = bytes + 4 + (mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17));
        std::memcpy (tag, "Xing", 4);
        if (xingFrames)
        {
            tag[7] = 1;
            for (int i = 0; i < 4; ++i)
                tag[8 + i] = static_cast<juce::uint8> (*xingFrames >> (24 - 8 * i));
        }
    }
    return frame;
}

juce::MemoryBlock frames (juce::uint32 header, int count)
{
    const auto frame = mpegFrame (header);
    juce::MemoryBlock block;
    for (int i = 0; i < count; ++i)
        block.append (frame.getData(), frame.getSize());
    return block;
}

juce::MemoryBlock id3v2 (juce::uint32 size, bool footer = false)
{
    return join ({ text ("ID3"), bigEndian (0x0400, 2), bigEndian (footer ? 0x10 : 0, 1),
                   bigEndian (size, 4), juce::MemoryBlock (size + (footer ? 10 : 0), true) });
}

juce::MemoryBlock id3v1()
{
    juce::MemoryBlock tag (128, true);
    std::memcpy (tag.getData(), "TAG", 3);
    return tag;
}

juce::MemoryBlock littleEndian (juce::uint32 value)
{
    juce::MemoryBlock block;
    for (int i = 0; i < 4; ++i)
    {
        const auto byte = static_cast<char> ((value >> (8 * i)) & 0xff);
        block.append (&byte, 1);
    }
    return block;
}

juce::MemoryBlock apeItem (const char* key, const juce::MemoryBlock& value, bool binary = false)
{
    return join ({ littleEndian (static_cast<juce::uint32> (value.getSize())), littleEndian (binary ? 2u : 0u),
                   text (key), juce::MemoryBlock (1, true), value });
}

juce::MemoryBlock apeTag (const juce::MemoryBlock& item, bool withHeader)
{
    const auto part = [&] (bool isHeader)
    {
        const auto flags = (withHeader ? 0x80000000u : 0u) | (isHeader ? 0x20000000u : 0u);
        return join ({ text ("APETAGEX"), littleEndian (2000),
                       littleEndian (static_cast<juce::uint32> (item.getSize()) + 32), littleEndian (1),
                       littleEndian (flags), juce::MemoryBlock (8, true) });
    };
    return withHeader ? join ({ part (true), item, part (false) })
                      : join ({ item, part (false) });
}

void testMp3Priming (const std::function<void (bool, const char*)>& check)
{
   #if JUCE_USE_MP3AUDIOFORMAT
    // A 32 kbps frame holds 68 reservoir bytes, so priming needs eight frames before the anchor.
    juce::MemoryInputStream stream (frames (mpeg1LowBitrate, 100), true);
    const auto index = cratesnip::indexStandardMp3Frames (stream, 0, nullptr);
    juce::MP3AudioFormat format;
    const auto startFor = [&] (int frame) -> juce::int64
    {
        const auto primed = index ? cratesnip::openPrimedMp3Reader (format, stream, *index, frame * 1152) : std::nullopt;
        return primed ? primed->rawStart : -1;
    };
    check (startFor (6) == 0, "a cut with too few frames before it decodes from the beginning");
    check (startFor (90) == 84 * 1152, "a later cut in the same file seeks close to its start");
   #else
    juce::ignoreUnused (check);
   #endif
}

void testMp3FrameScanning (const std::function<void (bool, const char*)>& check)
{
    const auto start = [] (const juce::MemoryBlock& data)
    {
        juce::MemoryInputStream stream (data, false);
        return cratesnip::findMp3Start (stream);
    };
    const auto count = [] (const juce::MemoryBlock& data, juce::int64 firstFrame, const std::atomic_bool* cancel = nullptr)
    {
        juce::MemoryInputStream stream (data, false);
        return cratesnip::countMp3Frames (stream, firstFrame, cancel);
    };

    // findMp3Start
    const auto tagged = start (join ({ id3v2 (16), frames (mpeg1Stereo, 2) }));
    check (tagged && tagged->offset == 26 && ! tagged->lowRate, "the first MPEG-1 frame follows the ID3v2 tag");
    const auto untagged = start (frames (mpeg2Stereo, 2));
    check (untagged && untagged->offset == 0 && untagged->lowRate, "an untagged MPEG-2 frame is found at the start and is low-rate");
    const auto junk = start (join ({ id3v2 (16), juce::MemoryBlock (1000, true), frames (mpeg1Stereo, 2) }));
    check (junk && junk->offset == 1026 && ! junk->lowRate, "junk between the tag and the first frame is skipped");
    const auto farJunk = start (join ({ juce::MemoryBlock (40000, true), frames (mpeg1Stereo, 2) }));
    check (! farJunk, "a first frame beyond the 32 KB sync search is not found");
    check (! start (frames (layer2Stereo, 2)), "a Layer II stream has no Layer III start");
    check (! start (juce::MemoryBlock (4, true)), "a stream with no frame has no start");

    // countMp3Frames on standard-rate streams without Xing/Info
    const auto plain = frames (mpeg1Stereo, 10);

   #if JUCE_USE_MP3AUDIOFORMAT
    // At maximum zoom several adjacent pixels query the same audio sample.
    struct CountingInput final : juce::MemoryInputStream
    {
        using juce::MemoryInputStream::MemoryInputStream;
        int read (void* dest, int size) override
        {
            ++reads;
            return juce::MemoryInputStream::read (dest, size);
        }
        int reads = 0;
    };

    auto countingStream = std::make_unique<CountingInput> (plain, false);
    auto& input = *countingStream;
    const auto index = cratesnip::indexStandardMp3Frames (input, 0, nullptr);
    std::unique_ptr<juce::InputStream> stream (std::move (countingStream));
    auto waveform = index ? cratesnip::openRandomAccessMp3Reader (
                                stream, std::make_shared<cratesnip::Mp3FrameIndex> (*index)) : nullptr;
    check (waveform != nullptr, "open indexed waveform for repeated pixel reads");
    if (waveform != nullptr)
    {
        juce::Range<float> levels[2];
        waveform->readMaxLevels (1234, 1, levels, 2);
        const auto initialReads = input.reads;
        waveform->readMaxLevels (1234, 1, levels, 2);
        check (input.reads == initialReads, "a duplicate waveform pixel does not reopen the MP3 decoder");
    }
   #endif
    const auto counted = count (plain, 0);
    check (counted && counted->samples == 11520 && counted->sampleRate == 44100
           && counted->bytes == juce::Range<juce::int64> (0, static_cast<juce::int64> (plain.getSize())),
           "ten MPEG-1 frames hold 11,520 samples");

    const auto afterTag = join ({ id3v2 (16), plain });
    const auto offsetCount = count (afterTag, 26);
    check (offsetCount && offsetCount->samples == 11520 && offsetCount->bytes.getStart() == 26,
           "counting starts at the frame after the ID3v2 tag");

    const auto padded = join ({ frames (mpeg1Stereo, 3), frames (mpeg1StereoPadded, 2), frames (mpeg1Stereo, 3) });
    const auto paddedCount = count (padded, 0);
    check (paddedCount && paddedCount->samples == 8 * 1152, "frames with the padding bit are one byte longer");

    const auto withId3v1 = count (join ({ plain, id3v1() }), 0);
    check (withId3v1 && withId3v1->samples == 11520
           && withId3v1->bytes.getEnd() == static_cast<juce::int64> (plain.getSize()),
           "a trailing ID3v1 tag ends the count without changing it");

    auto truncated = plain;
    truncated.setSize (truncated.getSize() - 100);
    check (! count (truncated, 0), "a truncated last MPEG-1 frame falls back to the native length");

    check (! count (join ({ plain, juce::MemoryBlock (64, true) }), 0),
           "unrecognised trailing data falls back to the native length");

    const auto plainEnd = static_cast<juce::int64> (plain.getSize());
    const auto title = apeItem ("Title", text ("Tagged MP3"));
    for (const auto withHeader : { false, true })
    {
        const auto tag = apeTag (title, withHeader);
        const auto ape = count (join ({ plain, tag }), 0);
        check (ape && ape->samples == 11520 && ape->bytes.getEnd() == plainEnd,
               withHeader ? "a trailing APEv2 tag with a header ends the count without changing it"
                          : "a trailing APEv2 tag without a header ends the count without changing it");
        const auto apeAndId3v1 = count (join ({ plain, tag, id3v1() }), 0);
        check (apeAndId3v1 && apeAndId3v1->samples == 11520 && apeAndId3v1->bytes.getEnd() == plainEnd,
               "an APEv2 tag followed by ID3v1 ends the count without changing it");
    }

    const auto footerOnlyTag = apeTag (title, false);
    check (! count (join ({ plain, juce::MemoryBlock (8, true), footerOnlyTag }), 0),
           "data between the audio and an APEv2 tag falls back to the native length");
    const auto changeFooter = [&] (int field, juce::uint32 value)
    {
        auto tag = footerOnlyTag;
        tag.copyFrom (littleEndian (value).getData(), static_cast<int> (tag.getSize()) - 32 + field, 4);
        return tag;
    };
    check (! count (join ({ plain, changeFooter (8, 3000) }), 0),
           "an unsupported APEv2 version falls back to the native length");
    check (! count (join ({ plain, changeFooter (20, 0x20000000u) }), 0),
           "an APEv2 header cannot stand in for the footer");
    check (! count (join ({ plain, changeFooter (20, 0x40000000u) }), 0),
           "an APEv2 footer flag cannot say that the footer is absent");

    auto mismatchedHeader = apeTag (title, true);
    mismatchedHeader.copyFrom (littleEndian (1000).getData(), 8, 4);
    check (! count (join ({ plain, mismatchedHeader }), 0),
           "an APEv2 footer that declares a header requires a matching header");

    // The little-endian value length starts with a valid MPEG-1 frame header.
    juce::MemoryBlock artwork (0x0010fbff, true);
    artwork.copyFrom ("cover.png", 0, 9);
    auto artTag = apeTag (apeItem ("Cover Art (Front)", artwork, true), false);
    const auto withArtwork = count (join ({ plain, artTag }), 0);
    check (withArtwork && withArtwork->samples == 11520 && withArtwork->bytes.getEnd() == plainEnd,
           "an MPEG sync pattern at the start of a footer-only APEv2 tag is skipped");
    artTag.copyFrom ("TAG", static_cast<int> (artTag.getSize()) - 128, 3);
    const auto withTagMarkerInArtwork = count (join ({ plain, artTag }), 0);
    check (withTagMarkerInArtwork && withTagMarkerInArtwork->samples == 11520,
           "an ID3v1 marker inside an APEv2 item does not hide its footer");

    auto tagMarkerInAudio = plain;
    tagMarkerInAudio.copyFrom ("TAG", static_cast<int> (plainEnd) - 128, 3);
    const auto complete = count (tagMarkerInAudio, 0);
    check (complete && complete->samples == 11520 && complete->bytes.getEnd() == plainEnd,
           "an ID3v1 marker inside the final MPEG frame does not shorten the frame count");
    check (! count (join ({ frames (mpeg1Stereo, 5), frames (mpeg1Mono, 5) }), 0),
           "an MPEG-1 switch between stereo and mono falls back to the native length");
    check (! count (join ({ frames (mpeg1Stereo, 5), frames (mpeg1At48k, 5) }), 0),
           "a sample-rate change falls back to the native length");

    const auto withXing = [&] (std::optional<juce::uint32> recorded, const juce::MemoryBlock& audio)
    {
        return join ({ mpegFrame (mpeg1Stereo, true, recorded), audio });
    };
    check (! count (withXing (10, plain), 0), "a plausible MPEG-1 Xing/Info frame count leaves the length to the native reader");
    for (const auto recorded : { std::optional<juce::uint32>(), std::optional<juce::uint32> (0u), std::optional<juce::uint32> (0x55555555u) })
    {
        const auto recounted = count (withXing (recorded, plain), 0);
        check (recounted && recounted->samples == 11520 && recounted->bytes.getStart() == 417,
               "a missing, zero or impossible Xing/Info frame count is replaced by counting the audio frames");
    }
    const auto damaged = join ({ plain, juce::MemoryBlock (1000, true), plain });
    const auto pastDamage = count (withXing ({}, damaged), 0);
    check (pastDamage && pastDamage->samples == 2 * 11520, "counting without a Xing/Info frame count continues past damage");
    const auto cutShort = count (withXing ({}, truncated), 0);
    check (cutShort && cutShort->samples == 9 * 1152, "a truncated last frame is left out when Xing/Info has no frame count");

    // countMp3Frames on low-rate streams
    const auto lowRate = frames (mpeg2Stereo, 20);
    const auto lowCount = count (lowRate, 0);
    check (lowCount && lowCount->samples == 20 * 576 && lowCount->sampleRate == 22050,
           "an MPEG-2 frame holds 576 samples");

    const auto lowXing = join ({ mpegFrame (mpeg2Stereo, true), lowRate });
    const auto lowXingCount = count (lowXing, 0);
    check (lowXingCount && lowXingCount->samples == 20 * 576 && lowXingCount->bytes.getStart() == 261,
           "an MPEG-2 Xing/Info frame is metadata and adds no samples");

    auto lowTruncated = lowRate;
    lowTruncated.setSize (lowTruncated.getSize() - 100);
    const auto lowTruncatedCount = count (lowTruncated, 0);
    check (lowTruncatedCount && lowTruncatedCount->samples == 19 * 576,
           "a truncated MPEG-2 stream counts only its complete frames");

    const auto lowMixed = count (join ({ frames (mpeg2Stereo, 5), frames (mpeg2Mono, 5) }), 0);
    check (lowMixed && lowMixed->samples == 10 * 576, "MPEG-2 frames count across a stereo and mono switch");

    testMp3Priming (check);

    // Failure handling
    check (! count (plain, 1), "a first frame offset that isn't a header counts nothing");
    check (! count (frames (layer2Stereo, 10), 0), "a Layer II stream counts nothing");
    const std::atomic_bool cancelled { true };
    check (! count (plain, 0, &cancelled), "a cancelled count returns nothing");
}

} // namespace

int runGaplessTests()
{
    int failures = 0;
    const auto check = [&] (bool ok, const char* description)
    {
        if (! ok)
        {
            ++failures;
            std::cout << "FAIL: " << description << "\n";
        }
    };

    const auto read = [] (const juce::MemoryBlock& data, const char* name)
    {
        juce::MemoryInputStream stream (data, false);
        return cratesnip::readGaplessInfo (stream, juce::File::getCurrentWorkingDirectory().getChildFile (name));
    };
    const auto trimmed = [] (double rate, juce::int64 frames, const std::optional<cratesnip::GaplessInfo>& info)
    {
        auto reader = cratesnip::trimToRealAudio (std::make_unique<SilentReader> (rate, frames), info);
        return reader->lengthInSamples;
    };

    // ffmpeg's AAC encoder, measured: 1024 frames of priming, 3 s of real audio at 44.1 kHz.
    const auto editList = read (movie (soundTrack (44100, 1024, 3000)), "track.m4a");
    check (editList && editList->skipFrames == 1024 && editList->lengthFrames == 132300 && editList->timescale == 44100,
           "an M4A edit list records the priming and real length");
    check (trimmed (44100, 134144, editList) == 132300, "the edit list trims a decoded AAC to its real length");
    check (trimmed (48000, 145980, editList) == 144000, "edit list values convert to the decoder's rate");

    const auto apple = read (movie (join ({ soundTrack (44100, 2112, 3000),
                                            iTunSmpb (" 00000000 00000840 000001CA 0000000000020F58 00000000") })),
                             "track.m4a");
    check (apple && apple->skipFrames == 2112 && apple->lengthFrames == 0x20F58 && apple->timescale == 0,
           "iTunes' iTunSMPB tag is preferred to the edit list");

    // Invalid digits and overflowing lengths both used to turn this one-second cut into one frame.
    for (const auto* malformedLength : { "0000000000000G01", "10000000000000001" })
    {
        const auto tag = iTunSmpb (juce::String (" 00000000 00000400 000000BC ") + malformedLength);
        const auto info = read (movie (join ({ soundTrack (44100, 1024, 1000), tag })), "track.m4a");
        check (trimmed (44100, 45312, info) == 44100,
               "a malformed iTunSMPB length falls back to the edit list and preserves all 44,100 frames");
    }

    // LAME, measured: 576 frames of encoder delay plus the decoder's 529, then 756 of padding.
    const auto lame = read (mp3WithLameTag (576, 756), "track.mp3");
    check (lame && lame->skipFrames == 1105, "the LAME tag's encoder delay plus the decoder's delay is skipped");
    check (trimmed (44100, 133632, lame) == 132300, "the LAME tag's padding is trimmed from the end");

    // At 22.05 kHz, frames hold 576 samples, but JUCE reports twice the real length.
    const auto halfRate = read (mp3WithLameTag (576, 1242, true, 118), "track.mp3");
    check (halfRate && halfRate->skipFrames == 1105 && halfRate->lengthFrames == 66150,
           "an MPEG-2 MP3's length comes from its recorded frame count");
    check (trimmed (22050, 133542, halfRate) == 66150, "the frame count corrects JUCE's doubled MPEG-2 length");

    auto protectedFrame = mp3WithLameTag (576, 1242, true, 118);
    constexpr size_t id3Bytes = 26;
    static_cast<juce::uint8*> (protectedFrame.getData())[id3Bytes + 1] = 0xf2; // Clear the protection bit.
    protectedFrame.setSize (128);
    const auto protectedTag = read (protectedFrame, "track.mp3");
    check (protectedTag && protectedTag->skipFrames == 1105 && protectedTag->lengthFrames == 66150,
           "a short CRC-protected MPEG-2 stream keeps the standard Xing offset");

    check (! read (mp3WithLameTag (576, 756), "track.aac"), "formats without padding records are left alone");
    check (! read (movie ({}), "track.m4a"), "an M4A with no sound track is left alone");
    check (trimmed (44100, 1000, cratesnip::GaplessInfo { 5000 }) == 1000, "a skip longer than the audio is ignored");

    // The LAME tag must be read from the frame right after the ID3v2 tag and its footer.
    const auto lameTagged = mp3WithLameTag (576, 756);
    const juce::MemoryBlock lameFrame (static_cast<const char*> (lameTagged.getData()) + id3Bytes, lameTagged.getSize() - id3Bytes);
    const auto footer = read (join ({ id3v2 (16, true), lameFrame }), "track.mp3");
    check (footer && footer->skipFrames == 1105, "an ID3v2 footer is skipped before the LAME tag");

    // Like the decoder, look past junk between the ID3v2 tag and the frame holding the LAME tag.
    const auto junk = read (join ({ id3v2 (16), juce::MemoryBlock (1000, true), lameFrame }), "track.mp3");
    check (junk && junk->skipFrames == 1105 && junk->lengthFrames == -(576 + 756),
           "junk before the first frame doesn't hide the LAME tag");

    auto freeFormat = lameTagged;
    static_cast<juce::uint8*> (freeFormat.getData())[id3Bytes + 2] = 0;
    const auto freeFormatTag = read (freeFormat, "track.mp3");
    check (freeFormatTag && freeFormatTag->skipFrames == 1105,
           "a free-format header still allows reading a LAME tag at the start");

    testMp3FrameScanning (check);

    return failures;
}
