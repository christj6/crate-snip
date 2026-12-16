#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <optional>
#include <vector>

namespace juce { class AudioTransportSource; }

namespace cratesnip
{

// The start frame is included and the end frame is excluded.
using FrameRange = juce::Range<juce::int64>;

// JUCE's export helper leaves one entry in its 128-slot table for a null terminator.
inline constexpr unsigned maxSupportedChannels = 127;

constexpr bool isSupportedChannelCount (unsigned channels)
{
    return channels > 0 && channels <= maxSupportedChannels;
}

inline constexpr auto unsupportedChannelCount = "CrateSnip supports audio with 1 to 127 channels.";

std::unique_ptr<juce::AudioFormatReader> makeRegionReader (std::unique_ptr<juce::AudioFormatReader>,
                                                         FrameRange);

std::unique_ptr<juce::AudioFormatReaderSource> makePreviewSource (std::unique_ptr<juce::AudioFormatReader>,
                                                                  FrameRange, bool looping);

class BufferedPreview final : public juce::BufferingAudioSource
{
public:
    BufferedPreview (std::unique_ptr<juce::AudioFormatReaderSource>, juce::TimeSliceThread&);
    void attachTo (juce::AudioTransportSource&);
    double getSampleRate() const { return readerRate; }
    juce::int64 getTotalLength() const override;

private:
    const double readerRate;
    juce::AudioFormatReaderSource* const memoryLoop;
};

struct Region
{
    FrameRange frames;
    juce::String suggestedFilename;
    juce::String name;
};

inline constexpr auto wavExtension = ".wav";

juce::String stripFilenameControls (const juce::String&);
juce::String withoutWavExtension (const juce::String&);
juce::String regionFilename (const Region&);

struct SourceVersion
{
    juce::uint64 volume;
    juce::uint64 fileIndex;
    juce::uint64 bytes;
    juce::uint64 lastWrite;
    juce::int64 changeTime;

    bool operator== (const SourceVersion&) const = default;
};

// Opens the source to read its version or to decode from the same handle. Preview allows
// tag edits, renames, and deletes. Export holds the source steady until it completes.
class SourceFileAccess final : public juce::InputStream
{
public:
    enum class Sharing { blockWriters, allowWriters };

    explicit SourceFileAccess (const juce::File&, Sharing = Sharing::blockWriters);
    std::optional<SourceVersion> version() const;

    /** True when the source couldn't be opened because another program has it open, such as a tag editor. */
    bool isInUseElsewhere() const;

    juce::int64 getTotalLength() override;
    juce::int64 getPosition() override;
    bool setPosition (juce::int64) override;
    bool isExhausted() override;
    int read (void*, int) override;

private:
    struct CloseHandle
    {
        void operator() (void*) const noexcept;
    };
    std::unique_ptr<void, CloseHandle> handle;
    juce::uint32 openError = 0;
    juce::int64 position = 0;
};

inline constexpr auto sourceUnavailable = "The source changed or is unavailable. Reopen the track in CrateSnip.";
inline constexpr auto sourceInUse = "Another program is using the source file, such as a tag editor. Close it and try again.";

/** sourceInUse when another program holds the source open, otherwise sourceUnavailable. */
juce::String sourceAccessError (const SourceFileAccess&);

struct AudioOpenError
{
    juce::String decoders;
    juce::String message;
};

std::unique_ptr<juce::AudioFormatReader> openAudioReader (juce::AudioFormatManager&, const juce::File&,
                                                         const std::atomic_bool* cancelled = nullptr,
                                                         AudioOpenError* failure = nullptr);

AudioOpenError describeAudioOpenFailure (const juce::AudioFormatManager&, const juce::File&,
                                        const juce::AudioFormatReader* unusableReader = nullptr);

struct PreviewPcmWindow;

struct VerifiedPreview
{
    std::unique_ptr<juce::AudioFormatReaderSource> source;
    juce::String error;
    std::shared_ptr<const PreviewPcmWindow> loopCache {};
};

VerifiedPreview openVerifiedPreview (juce::AudioFormatManager&, const juce::File&,
                                     const std::optional<SourceVersion>& expectedVersion, FrameRange, bool looping,
                                     const std::atomic_bool* cancelled = nullptr,
                                     std::shared_ptr<const PreviewPcmWindow> loopCache = {});

struct ExportResult
{
    juce::File file;
    juce::String error;
};

std::vector<Region> failedExportCuts (const std::vector<Region>&, const std::vector<ExportResult>&);

ExportResult exportRegion (std::unique_ptr<juce::AudioFormatReader>, FrameRange,
                           const juce::File& destination, const std::atomic_bool* cancelled = nullptr);

/** Deletes unfinished exports with CrateSnip's temporary filename format, such as those a power loss
    leaves in the folder. Exports in progress keep their files open, so Windows protects them.
    Returns how many were deleted.
*/
int deleteLeftoverExports (const juce::File& folder);

std::vector<ExportResult> exportRegions (const juce::File& source, SourceVersion, const std::vector<Region>&,
                                         const juce::File& folder, const std::atomic_bool* cancelled = nullptr);

} // namespace cratesnip
