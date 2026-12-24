#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <memory>
#include <optional>
#include <vector>

namespace cratesnip
{

/** Where a lossy file's real audio sits within its decoded output. Encoders add silence at the
    start (and decoders add a little more) and pad the end. foobar2000 removes it using the file's
    own records of it, so its playhead counts from the first real sample; CrateSnip must do the same
    for the playhead and its cuts to line up.
*/
struct GaplessInfo
{
    juce::int64 skipFrames = 0;

    /** The real audio's length. A negative value is relative to the decoded length instead. */
    std::optional<juce::int64> lengthFrames;

    /** Units per second of the values above, or 0 when they're already in decoded frames. */
    juce::uint32 timescale = 0;
};

/** Reads the padding recorded in an MP3's LAME tag, or an MP4/M4A's iTunSMPB tag or edit list.
    Returns nothing for other formats, or files with no record (where foobar2000 doesn't trim
    either). The stream's position is left undefined.
*/
std::optional<GaplessInfo> readGaplessInfo (juce::InputStream&, const juce::File& file);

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
std::optional<Mp3FrameCount> countMp3Frames (juce::InputStream&, juce::int64 firstFrame,
                                            const std::atomic_bool* cancelled);

struct Mp3FrameIndex
{
    Mp3FrameCount audio;
    std::vector<juce::int64> offsets;
};

/** Indexes complete standard-rate Layer III streams, including streams with Xing/Info tags.
    If the last frame is incomplete, truncatedAt receives the raw sample count before it.
*/
std::optional<Mp3FrameIndex> indexStandardMp3Frames (juce::InputStream&, juce::int64 firstFrame,
                                                    const std::atomic_bool* cancelled,
                                                    std::optional<juce::int64>* truncatedAt = nullptr);

struct PrimedMp3Reader
{
    std::unique_ptr<juce::AudioFormatReader> reader;
    juce::int64 rawStart;
};

/** Opens a forward-only decode near the cut, or from the beginning when too little audio precedes the
    cut to prime the decoder. The caller retains ownership of the source stream.
*/
std::optional<PrimedMp3Reader> openPrimedMp3Reader (juce::AudioFormat&, juce::InputStream&,
                                                   const Mp3FrameIndex&, juce::int64 rawCutStart);

/** Reads an indexed standard-rate MP3 at any position with the same samples as a continuous decode.
    JUCE's own seek can land a frame (1,152 samples) away, which shifted the zoomed-in waveform. A read at
    a new position opens a primed decode near it, and reads at increasing positions continue that decode.
    The reader takes the stream on success and leaves it with the caller otherwise.
*/
std::unique_ptr<juce::AudioFormatReader> openRandomAccessMp3Reader (std::unique_ptr<juce::InputStream>&,
                                                                   std::shared_ptr<const Mp3FrameIndex>);

/** Gives the playable interval in the raw reader's frame coordinates. */
juce::Range<juce::int64> realAudioRange (const juce::AudioFormatReader&, const std::optional<GaplessInfo>&);

/** Wraps a reader so it starts at the first real sample and stops at the last. Returns the reader
    unchanged when the info doesn't fit it.
*/
std::unique_ptr<juce::AudioFormatReader> trimToRealAudio (std::unique_ptr<juce::AudioFormatReader>,
                                                         const std::optional<GaplessInfo>&);

} // namespace cratesnip
