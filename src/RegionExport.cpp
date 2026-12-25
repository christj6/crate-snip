#include "RegionExport.h"
#include "AiffAudio.h"
#include "FlacExport.h"
#include "RegionAudio.h"
#include "TemporaryExport.h"

namespace cratesnip
{

std::vector<Region> failedExportCuts (const std::vector<Region>& cuts, const std::vector<ExportResult>& results)
{
    std::vector<Region> failed;
    const auto attempted = juce::jmin (cuts.size(), results.size());
    for (size_t i = 0; i < attempted; ++i)
        if (results[i].error.isNotEmpty())
            failed.push_back (cuts[i]);
    return failed;
}

namespace
{

constexpr auto unreadableRegion = "Could not read the selected region.";

// The writer returns false for a failed read or a failed write. This tells them apart.
class ExportSection final : public juce::AudioSubsectionReader
{
public:
    using juce::AudioSubsectionReader::AudioSubsectionReader;

    bool readSamples (int* const* destination, int channels, int offset, juce::int64 start, int count) override
    {
        if (! AudioSubsectionReader::readSamples (destination, channels, offset, start, count))
            readFailed = true;
        return ! readFailed;
    }

    bool readFailed = false;
};

// Copies the region to the WAV. Returns an error if any of it can't be read or written.
juce::String writeRegion (ExportSection& section, [[maybe_unused]] juce::InputStream* flacInput,
                          [[maybe_unused]] FrameRange region, juce::AudioFormatWriter& writer,
                          const std::atomic_bool* cancelled)
{
   #if JUCE_USE_FLAC
    // JUCE's FLAC reader can silently zero-fill a failed seek or short decode.
    if (flacInput != nullptr)
        return writeFlacRegion (*flacInput, region, writer, cancelled);
   #endif

    constexpr juce::int64 blockSize = 65536;
    for (juce::int64 offset = 0; offset < section.lengthInSamples;)
    {
        if (cancelled != nullptr && cancelled->load())
            return "Export cancelled.";

        const auto frames = juce::jmin (blockSize, section.lengthInSamples - offset);
        if (! writer.writeFromAudioReader (section, offset, frames))
            return section.readFailed ? unreadableRegion : "Could not finish writing the WAV.";

        offset += frames;
    }

    return {};
}

ExportResult exportRegionFromReader (juce::AudioFormatReader* reader, FrameRange region,
                                     const juce::File& destination, const std::atomic_bool* cancelled)
{
    if (reader != nullptr && ! isSupportedChannelCount (reader->numChannels))
        return { {}, unsupportedChannelCount };

    if (! canReadRegion (reader, region))
        return { {}, unreadableRegion };

    if (const auto error = checkAiffRegion (*reader, region, cancelled); error.isNotEmpty())
        return { {}, error };

    auto layout = reader->getChannelLayout();
    ExportSection section (reader, region.getStart(), region.getLength(), false);
    juce::InputStream* flacInput = nullptr;
   #if JUCE_USE_FLAC
    if (reader->getFormatName() == juce::FlacAudioFormat().getFormatName())
        flacInput = reader->input;
    if (flacInput != nullptr && section.numChannels >= 3 && section.numChannels <= 8)
    {
        const auto flacLayout = readFlacSurroundLayout (*flacInput, section.numChannels, cancelled);
        if (cancelled != nullptr && cancelled->load())
            return { {}, "Export cancelled." };
        if (flacLayout)
            layout = *flacLayout;
        else if (section.numChannels > 6)
            return { {}, "Could not read a WAV-compatible speaker layout from the FLAC." };
        // The native reader supplies the standard layout as the fallback for up to 5.1.
    }
   #endif

    juce::WavAudioFormat wav;
    const auto channels = static_cast<int> (section.numChannels);
    const auto isSevenOrEightChannels = channels == 7 || channels == 8;
    if (layout.size() != channels || ! wav.isChannelLayoutSupported (layout) || hasGuessedWavLayout (*reader))
        layout = channels <= 2 ? juce::AudioChannelSet::canonicalChannelSet (channels)
                               : juce::AudioChannelSet::discreteChannels (channels);

    // JUCE only writes an extensible RIFF header when the mask is nonzero. Reserve its mask field
    // for unlabeled 7- and 8-channel exports so the finished WAV explicitly leaves those speakers unspecified.
    const auto writeZeroMask = isSevenOrEightChannels && layout.isDiscreteLayout();
    const auto temporaryMask = writeZeroMask ? (1u << channels) - 1u : 0u;
    if (writeZeroMask)
        layout = juce::AudioChannelSet::fromWaveChannelMask (static_cast<int> (temporaryMask));

    TemporaryExport temporary (destination, temporaryMask);
    auto output = temporary.createStream();
    if (output == nullptr)
        return { {}, temporary.getOpenError() };

    const auto options = juce::AudioFormatWriterOptions()
                             .withSampleRate (section.sampleRate)
                             .withNumChannels (channels)
                             .withBitsPerSample (24)
                             .withChannelLayout (layout);

    auto writer = wav.createWriterFor (output, options);
    if (writer == nullptr)
        return { {}, "Could not create a WAV with the source audio format." };

    if (const auto error = writeRegion (section, flacInput, region, *writer, cancelled); error.isNotEmpty())
        return { {}, error };

    if (! writer->flush())
        return { {}, "Could not finish writing the WAV." };

    writer.reset();
    return temporary.publish (cancelled);
}

std::vector<ExportResult> exportMp3Batch (juce::AudioFormatManager& formats, const juce::File& source,
                                         const SourceVersion& version, const std::vector<Region>& regions,
                                         const juce::File& folder, const std::atomic_bool* cancelled)
{
    auto stream = std::make_unique<SourceFileAccess> (source);
    if (stream->version() != version)
        return std::vector<ExportResult> (regions.size(), { {}, sourceAccessError (*stream) });

    AudioOpenError failure;
    const auto batch = openTrackCuts (formats, source, std::move (stream), version, { regions }, cancelled, &failure);
    if (cancelled != nullptr && cancelled->load())
        return {};
    if (batch.reader == nullptr)
        return std::vector<ExportResult> (regions.size(), { {}, failure.message.isNotEmpty() ? failure.message : unreadableRegion });

    std::vector<ExportResult> results;
    results.reserve (regions.size());
    for (const auto& region : regions)
    {
        if (cancelled != nullptr && cancelled->load())
            break;
        const auto frames = batch.rangeInReader (region.frames);
        if (! frames)
        {
            results.push_back ({ {}, batch.failedToDecode (region.frames) ? batch.missingAudioError : juce::String (unreadableRegion) });
            continue;
        }

        results.push_back (exportRegionFromReader (batch.reader.get(), *frames,
                                                   folder.getChildFile (regionFilename (region)), cancelled));
    }
    return results;
}

} // namespace

ExportResult exportRegion (std::unique_ptr<juce::AudioFormatReader> reader, FrameRange region,
                           const juce::File& destination, const std::atomic_bool* cancelled)
{
    return exportRegionFromReader (reader.get(), region, destination, cancelled);
}

std::vector<ExportResult> exportRegions (const juce::File& source, SourceVersion expectedVersion,
                                         const std::vector<Region>& regions, const juce::File& folder,
                                         const std::atomic_bool* cancelled)
{
    if (regions.empty() || (cancelled != nullptr && cancelled->load()))
        return {};

    const SourceFileAccess access (source);
    if (access.version() != expectedVersion)
        return std::vector<ExportResult> (regions.size(), { {}, sourceAccessError (access) });

    deleteLeftoverExports (folder);

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    if (source.hasFileExtension ("mp3"))
        return exportMp3Batch (formats, source, expectedVersion, regions, folder, cancelled);

    std::vector<ExportResult> results;
    results.reserve (regions.size());
    for (const auto& region : regions)
    {
        if (cancelled != nullptr && cancelled->load())
            break;

        AudioOpenError failure;
        auto reader = openAudioReader (formats, source, cancelled, &failure);
        if (failure.message.isNotEmpty())
            results.push_back ({ {}, std::move (failure.message) });
        else
            results.push_back (exportRegion (std::move (reader), region.frames,
                                             folder.getChildFile (regionFilename (region)), cancelled));
    }
    return results;
}

} // namespace cratesnip
