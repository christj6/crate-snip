#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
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

/** Counts complete audio frames. MPEG-1 files with a Xing/Info header use the native reader's length. */
std::optional<Mp3FrameCount> countMp3Frames (juce::InputStream&, juce::int64 firstFrame,
                                            const std::atomic_bool* cancelled);

/** Where each audio frame of an MPEG-1 Layer III stream starts, for exact random access. */
struct Mp3FrameIndex
{
    static constexpr int samplesPerFrame = 1152;

    /** One byte offset per audio frame, followed by the end of the last frame. */
    std::vector<juce::int64> offsets;
    juce::uint32 firstHeader = 0;
    int sampleRate = 0;
    unsigned numChannels = 0;

    juce::int64 numFrames() const { return offsets.empty() ? 0 : static_cast<juce::int64> (offsets.size()) - 1; }
    juce::int64 numSamples() const { return numFrames() * samplesPerFrame; }
};

/** Indexes the audio frames of a standard-rate (MPEG-1) stream, skipping a Xing/Info frame. Returns nothing
    for low-rate streams, free-format or damaged streams, a frame scan that stops short of the end or a
    trailing tag, or bit reservoir references that a decoder starting at the first frame couldn't satisfy.
*/
std::optional<Mp3FrameIndex> indexMp3Frames (juce::InputStream&, juce::int64 firstFrame,
                                            const std::atomic_bool* cancelled);

/** Gives the playable interval in the raw reader's frame coordinates. */
juce::Range<juce::int64> realAudioRange (const juce::AudioFormatReader&, const std::optional<GaplessInfo>&);

/** Wraps a reader so it starts at the first real sample and stops at the last. Returns the reader
    unchanged when the info doesn't fit it.
*/
std::unique_ptr<juce::AudioFormatReader> trimToRealAudio (std::unique_ptr<juce::AudioFormatReader>,
                                                         const std::optional<GaplessInfo>&);

} // namespace cratesnip
