#include "RegionAudio.h"

#include <cmath>
#include <iostream>

namespace
{

bool readSequentialCut (juce::AudioFormatReader& reader, cratesnip::FrameRange cut,
                        juce::AudioBuffer<float>& decoded)
{
    // Walk the reference from frame zero. Seeking straight to the cut would reproduce
    // the same Windows Media seek error and conceal it in both comparisons.
    juce::AudioBuffer<float> skipped (decoded.getNumChannels(), 4096);
    for (juce::int64 position = 0; position < cut.getStart();)
    {
        const auto count = static_cast<int> (juce::jmin (juce::int64 { skipped.getNumSamples() },
                                                        cut.getStart() - position));
        if (! reader.read (skipped.getArrayOfWritePointers(), skipped.getNumChannels(), position, count))
            return false;
        position += count;
    }

    return reader.read (decoded.getArrayOfWritePointers(), decoded.getNumChannels(),
                        cut.getStart(), decoded.getNumSamples());
}

juce::var probeFile (juce::AudioFormatManager& formats, const juce::File& file, const juce::File& referenceFile)
{
    juce::var record (new juce::DynamicObject);
    auto* row = record.getDynamicObject();
    row->setProperty ("file", file.getFileName());
    row->setProperty ("decoder", juce::String());

    const auto finish = [&] (const char* status, const juce::String& details = {})
    {
        row->setProperty ("status", juce::String (status));
        row->setProperty ("details", details);
        return record;
    };

    if (! file.existsAsFile())
        return finish ("Missing fixture");

    cratesnip::AudioOpenError failure;
    auto reader = cratesnip::openAudioReader (formats, file, nullptr, &failure);
    if (reader == nullptr || ! std::isfinite (reader->sampleRate) || reader->sampleRate <= 0
        || reader->numChannels == 0 || reader->lengthInSamples <= 0)
    {
        if (failure.message.isEmpty())
            failure = cratesnip::describeAudioOpenFailure (formats, file, reader.get());
        row->setProperty ("decoder", failure.decoders);
        return finish (failure.decoders.isEmpty() ? "No decoder" : "Could not open", failure.message);
    }

    row->setProperty ("decoder", reader->getFormatName());
    const auto rate = reader->sampleRate;
    if (! cratesnip::isSupportedChannelCount (reader->numChannels))
        return finish ("Could not open", cratesnip::unsupportedChannelCount);

    const auto channels = static_cast<int> (reader->numChannels);
    const auto length = reader->lengthInSamples;

    const auto windowsMedia = file.hasFileExtension ("wma;asf");
    auto start = windowsMedia ? juce::jmax (juce::int64 { 0 }, length / 2 - 6144) : length / 4;
    // Opus seek pre-roll can differ between decoders. Use their common starting point
    // for the independent speaker check.
    if (referenceFile != juce::File() && file.hasFileExtension ("opus"))
        start = 0;
    const auto count = static_cast<int> (juce::jmin (windowsMedia ? juce::int64 { 12288 } : juce::int64 { 4096 },
                                                    length - start));
    const cratesnip::FrameRange cut { start, start + count };
    const auto previewChannels = juce::jmin (2, channels);
    juce::AudioBuffer<float> decoded (channels, count);
    int expectedWavMask = 0;
    if (referenceFile != juce::File())
    {
        auto reference = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (referenceFile));
        if (reference != nullptr)
            expectedWavMask = reference->metadataValues.getValue ("ChannelMask", {}).getIntValue();
        if (reference == nullptr || expectedWavMask == 0
            || reference->sampleRate != rate || reference->numChannels != reader->numChannels
            || reference->lengthInSamples < cut.getEnd()
            || ! reference->read (decoded.getArrayOfWritePointers(), channels, start, count))
            return finish ("Decode failed", "Could not read the independent WAV reference and its speaker mask.");
    }
    else if (windowsMedia)
    {
        // Bypass CrateSnip's reader setup to get an independent reference.
        auto reference = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (file));
        if (reference == nullptr || reference->sampleRate != rate || reference->numChannels != reader->numChannels
            || reference->lengthInSamples < cut.getEnd() || ! readSequentialCut (*reference, cut, decoded))
            return finish ("Decode failed", "Could not read the sequential Windows Media reference.");
    }
    else if (! reader->read (decoded.getArrayOfWritePointers(), channels, start, count))
    {
        return finish ("Decode failed");
    }

    const auto version = cratesnip::SourceFileAccess (file).version();
    const auto preview = cratesnip::openVerifiedPreview (formats, file, version, cut, false);
    if (preview.source == nullptr)
        return finish ("Preview failed", preview.error);

    juce::AudioBuffer<float> audition (previewChannels, count);
    preview.source->getNextAudioBlock ({ &audition, 0, count });

    juce::TemporaryFile output (".wav");
    const auto saved = cratesnip::exportRegions (file, *version, { { cut, output.getFile().getFileName(), {} } },
                                                output.getFile().getParentDirectory());
    if (saved.size() != 1)
        return finish ("Export failed", "The export did not return a result for the cut.");
    if (saved.front().error.isNotEmpty())
        return finish ("Export failed", saved.front().error);

    auto wav = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (saved.front().file));
    if (wav == nullptr || wav->lengthInSamples != count || wav->sampleRate != rate
        || wav->numChannels != static_cast<unsigned> (channels) || wav->bitsPerSample != 24)
        return finish ("Export failed", "The WAV did not preserve the region length, sample rate, or channel count.");

    if (expectedWavMask != 0 && wav->metadataValues.getValue ("ChannelMask", {}).getIntValue() != expectedWavMask)
        return finish ("Export failed", "The WAV speaker mask differed from the independent reference.");
    if (expectedWavMask == 0 && channels > 2 && wav->getChannelLayout() != reader->getChannelLayout())
        return finish ("Export failed", "The WAV did not preserve the speaker layout.");

    juce::AudioBuffer<float> exported (channels, count);
    if (! wav->read (exported.getArrayOfWritePointers(), channels, 0, count))
        return finish ("Export failed", "Could not read back the WAV.");

    // The independent floating-point decoder can round differently from JUCE's decoder.
    const auto tolerance = expectedWavMask != 0 ? 0.00002f : 0.000002f;
    juce::String previewMismatch, exportMismatch;
    for (int channel = 0; channel < channels; ++channel)
    {
        for (int frame = 0; frame < count; ++frame)
        {
            const auto sample = decoded.getSample (channel, frame);
            if (previewMismatch.isEmpty() && channel < previewChannels
                && ! (std::abs (audition.getSample (channel, frame) - sample) <= tolerance))
                previewMismatch = "Preview channel " + juce::String (channel + 1)
                                + " differed from the reference at frame " + juce::String (start + frame) + ".";

            if (exportMismatch.isEmpty()
                && ! (std::abs (exported.getSample (channel, frame) - juce::jlimit (-1.0f, 1.0f, sample)) <= tolerance))
                exportMismatch = "Exported channel " + juce::String (channel + 1)
                               + " differed from the reference at frame " + juce::String (start + frame) + ".";
        }
    }

    if (previewMismatch.isNotEmpty())
        return finish ("Preview failed", (previewMismatch + " " + exportMismatch).trimEnd());
    if (exportMismatch.isNotEmpty())
        return finish ("Export failed", exportMismatch);
    return finish ("Pass");
}

} // namespace

int probeAudioFormats (const juce::StringArray& files, const juce::String& referencePath)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    const auto directory = juce::File::getCurrentWorkingDirectory();
    const auto reference = referencePath.isNotEmpty() ? directory.getChildFile (referencePath) : juce::File();
    juce::Array<juce::var> results;
    for (const auto& path : files)
        results.add (probeFile (formats, directory.getChildFile (path), reference));

    std::cout << juce::JSON::toString (juce::var (results)) << '\n';
    return 0;
}

// For each file, reports the first frame louder than half scale. Run on encodings of one signal
// with a sudden onset, the frames should match the WAV's: a later frame means the decoder kept
// the encoder's start padding, which would shift the playhead and every cut.
int probeOnsets (const juce::StringArray& files)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    juce::Array<juce::var> results;
    for (const auto& path : files)
    {
        const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (path);
        juce::var record (new juce::DynamicObject);
        auto* row = record.getDynamicObject();
        row->setProperty ("file", file.getFileName());

        if (auto reader = cratesnip::openAudioReader (formats, file))
        {
            row->setProperty ("decoder", reader->getFormatName());
            row->setProperty ("rate", reader->sampleRate);
            row->setProperty ("frames", reader->lengthInSamples);

            juce::int64 onset = -1;
            juce::AudioBuffer<float> block (static_cast<int> (reader->numChannels), 4096);
            for (juce::int64 start = 0; onset < 0 && start < reader->lengthInSamples; start += block.getNumSamples())
            {
                const auto count = static_cast<int> (juce::jmin (juce::int64 { block.getNumSamples() },
                                                                reader->lengthInSamples - start));
                if (! reader->read (&block, 0, count, start, true, true))
                    break;
                for (int frame = 0; frame < count && onset < 0; ++frame)
                    if (std::abs (block.getSample (0, frame)) > 0.5f)
                        onset = start + frame;
            }
            row->setProperty ("onset", onset);
        }
        else
        {
            row->setProperty ("decoder", "none");
        }
        results.add (record);
    }

    std::cout << juce::JSON::toString (juce::var (results)) << '\n';
    return 0;
}
