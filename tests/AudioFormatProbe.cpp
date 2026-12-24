#include "Gapless.h"
#include "Mp3Reader.h"
#include "RegionAudio.h"
#include "RegionExport.h"
#include "RegionPreview.h"
#include "Mp3PreviewLoader.h"
#include "StereoDownmix.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <chrono>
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

    // Use the independent WAV's speaker positions when checking the stereo preview.
    auto expectedPreview = decoded;
    if (channels > 2)
    {
        const auto layout = expectedWavMask != 0 ? juce::AudioChannelSet::fromWaveChannelMask (expectedWavMask)
                                                 : reader->getChannelLayout();
        const auto gains = cratesnip::stereoDownmixGains (layout, channels);
        expectedPreview.setSize (2, count);
        expectedPreview.clear();
        for (int output = 0; output < 2; ++output)
            for (int channel = 0; channel < channels; ++channel)
                expectedPreview.addFrom (output, 0, decoded, channel, 0, count, gains[static_cast<size_t> (channel)][static_cast<size_t> (output)]);
    }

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
                && ! (std::abs (audition.getSample (channel, frame) - expectedPreview.getSample (channel, frame)) <= tolerance))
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

juce::String checkLateMp3Cut (juce::AudioFormatManager& formats, const juce::File& file,
                             juce::AudioFormatReader& reference)
{
    constexpr int count = 4096;
    const auto start = reference.lengthInSamples - 2 * count;
    const cratesnip::FrameRange cut { start, start + count };
    const auto channels = static_cast<int> (reference.numChannels);
    juce::AudioBuffer<float> expected (channels, count);
    if (start <= 0 || ! reference.read (expected.getArrayOfWritePointers(), channels, start, count)
        || expected.getMagnitude (0, 0, count) <= 0.05f)
        return "The independent decode has no audible cut near the end.";

    // FFmpeg and the application decoder can differ slightly in their synthesis.
    // The tolerance still detects a single-frame shift in the fixture's sine wave.
    const auto matchesReference = [&] (const juce::AudioBuffer<float>& actual)
    {
        constexpr float tolerance = 0.001f;
        for (int channel = 0; channel < channels; ++channel)
            for (int frame = 0; frame < count; ++frame)
                if (! (std::abs (actual.getSample (channel, frame) - expected.getSample (channel, frame)) <= tolerance))
                    return false;
        return true;
    };

    const auto version = cratesnip::SourceFileAccess (file).version();
    if (! version)
        return "Could not identify the MP3 source for the late cut.";

    const auto preview = cratesnip::openVerifiedPreview (formats, file, version, cut, false);
    if (preview.source == nullptr || preview.source->getTotalLength() != count)
        return "Could not preview the requested cut near the end. " + preview.error;

    juce::AudioBuffer<float> decoded (channels, count);
    preview.source->getNextAudioBlock ({ &decoded, 0, count });
    if (! matchesReference (decoded))
        return "The preview near the end differed from the independent decode.";

    juce::TemporaryFile output (".wav");
    const auto saved = cratesnip::exportRegions (file, *version, { { cut, output.getFile().getFileName(), {} } },
                                                output.getFile().getParentDirectory());
    if (saved.size() != 1)
        return "The export did not return a result for the cut near the end.";
    if (saved.front().error.isNotEmpty())
        return "Could not export the cut near the end. " + saved.front().error;

    auto wav = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (saved.front().file));
    if (wav == nullptr || wav->lengthInSamples != count || wav->sampleRate != reference.sampleRate
        || wav->numChannels != reference.numChannels
        || ! wav->read (decoded.getArrayOfWritePointers(), channels, 0, count))
        return "The exported WAV did not preserve the requested cut's format or length.";

    return matchesReference (decoded) ? juce::String()
                                      : "The exported cut near the end differed from the independent decode.";
}

juce::var probeMp3File (juce::AudioFormatManager& formats, const juce::File& file, const juce::File& referenceFile)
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

    auto reader = cratesnip::openAudioReader (formats, file);
    auto reference = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (referenceFile));
    if (reader == nullptr || reference == nullptr || reader->numChannels != reference->numChannels
        || reader->sampleRate != reference->sampleRate || reader->numChannels == 0)
        return finish ("Decode failed", "Could not open the MP3 and its independent WAV decode at the same rate.");

    row->setProperty ("decoder", reader->getFormatName());
    juce::StringArray errors;
    if (reader->lengthInSamples != reference->lengthInSamples)
        errors.add ("CrateSnip reported " + juce::String (reader->lengthInSamples)
                    + " frames. The independent decode had " + juce::String (reference->lengthInSamples) + " frames.");

    if (reader->sampleRate > 24000)
    {
        if (const auto error = checkLateMp3Cut (formats, file, *reference); error.isNotEmpty())
            errors.add (error);
        return errors.isEmpty() ? finish ("Pass") : finish ("MP3 timing failed", errors.joinIntoString (" "));
    }

    constexpr int loopFrames = 12288;
    constexpr int blockFrames = 512;
    const auto start = reference->lengthInSamples / 2 - loopFrames / 2;
    const cratesnip::FrameRange cut { start, start + loopFrames };
    const auto channels = static_cast<int> (juce::jmin (2u, reader->numChannels));
    juce::AudioBuffer<float> referenceAudio (channels, loopFrames);
    if (start <= 0 || cut.getEnd() > reference->lengthInSamples
        || ! reference->read (referenceAudio.getArrayOfWritePointers(), channels, start, loopFrames)
        || referenceAudio.getMagnitude (0, 0, loopFrames) <= 0.1f)
        return finish ("Invalid fixture", "The independent decode has no audible nonzero-start cut.");

    const auto version = cratesnip::SourceFileAccess (file).version();
    const auto preview = cratesnip::openVerifiedPreview (formats, file, version, cut, true);
    if (preview.source == nullptr)
        errors.add ("Could not start loop preview. " + preview.error);
    else if (preview.source->getTotalLength() != loopFrames || ! preview.source->isLooping())
        errors.add ("Loop preview did not preserve the selected frame range.");
    else
    {
        juce::AudioBuffer<float> audition (channels, loopFrames * 2);
        for (int offset = 0; offset < audition.getNumSamples(); offset += blockFrames)
            preview.source->getNextAudioBlock ({ &audition, offset, blockFrames });

        if (audition.getMagnitude (0, 0, loopFrames) <= 0.1f)
            errors.add ("The first loop pass lost the audible part of the marked cut.");

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto* samples = audition.getReadPointer (channel);
            for (int frame = 0; frame < loopFrames; ++frame)
            {
                if (! std::isfinite (samples[frame]) || samples[frame] != samples[loopFrames + frame])
                {
                    errors.add ("The second loop pass differed on channel " + juce::String (channel + 1)
                                + " at marked frame " + juce::String (start + frame) + ".");
                    break;
                }
            }
        }
    }
    return errors.isEmpty() ? finish ("Pass") : finish ("MP3 timing failed", errors.joinIntoString (" "));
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

int probeMp3Timing (const juce::String& mp3Path, const juce::String& referencePath)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    const auto directory = juce::File::getCurrentWorkingDirectory();
    juce::Array<juce::var> results { probeMp3File (formats, directory.getChildFile (mp3Path),
                                                  directory.getChildFile (referencePath)) };
    std::cout << juce::JSON::toString (juce::var (results)) << '\n';
    return 0;
}

int probeMp3PreviewAccuracy (const juce::String& mp3Path, bool nearEnd)
{
#if JUCE_USE_MP3AUDIOFORMAT
    constexpr int blockSize = 512;
    constexpr int longestCut = 4410;
    constexpr juce::int64 samplesPerFrame = 1152;

    const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (mp3Path);
    const auto version = cratesnip::SourceFileAccess (file).version();
    auto metadata = file.createInputStream();
    auto input = file.createInputStream();
    juce::MP3AudioFormat mp3;
    std::unique_ptr<juce::AudioFormatReader> raw (input != nullptr ? mp3.createReaderFor (input.release(), true) : nullptr);
    if (! version || ! metadata || ! raw || raw->sampleRate < 32000 || raw->sampleRate > 48000
        || raw->numChannels == 0 || raw->numChannels > 2)
    {
        std::cerr << "Specify a mono or stereo MPEG-1 Layer III fixture.\n";
        return 1;
    }

    // A native untagged VBR reader estimates its length from the first frame's bitrate.
    const auto gapless = cratesnip::readGaplessInfo (*metadata, file);
    if (const auto first = cratesnip::findMp3Start (*metadata); first && ! first->lowRate)
        if (const auto counted = cratesnip::countMp3Frames (*metadata, first->offset, nullptr))
            raw->lengthInSamples = counted->samples;

    const auto playable = cratesnip::realAudioRange (*raw, gapless);
    const auto channels = static_cast<int> (raw->numChannels);
    const auto rate = raw->sampleRate;
    const auto anchor = nearEnd ? playable.getEnd() - longestCut - 1
                                : static_cast<juce::int64> (2 * rate);
    const auto rawBoundary = anchor / samplesPerFrame * samplesPerFrame;
    const auto boundary = rawBoundary - playable.getStart();
    const auto firstStart = boundary - 1;

    // Consume the reference from zero so it cannot reproduce the same decoder seek error.
    const cratesnip::FrameRange referenceRange { rawBoundary - 1, rawBoundary + 1 + longestCut };
    if (firstStart < 0 || referenceRange.getEnd() > playable.getEnd())
    {
        std::cerr << "The MP3 fixture is too short for the boundary cuts.\n";
        return 1;
    }

    juce::AudioBuffer<float> reference (channels, static_cast<int> (referenceRange.getLength()));
    if (! readSequentialCut (*raw, referenceRange, reference) || reference.getMagnitude (0, reference.getNumSamples()) < 0.05f)
    {
        std::cerr << "Could not decode an audible reference for the three boundary cuts.\n";
        return 1;
    }

    juce::TimeSliceThread readAhead ("MP3 preview accuracy test");
    if (! readAhead.startThread())
    {
        std::cerr << "Could not start the preview reader thread.\n";
        return 1;
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    // The zoomed-in waveform reads the track at arbitrary positions. Out-of-order reads must still
    // match the continuous decode; JUCE's own MP3 seek can land a frame away.
    int randomAccessMismatches = 0;
    if (auto track = cratesnip::openAudioReader (formats, file))
    {
        for (const auto start : { boundary + 1, boundary - 1, boundary })
        {
            juce::AudioBuffer<float> read (channels, longestCut);
            if (! track->read (&read, 0, longestCut, start, true, true))
            {
                randomAccessMismatches += channels * longestCut;
                continue;
            }
            const auto offset = static_cast<int> (start - firstStart);
            for (int channel = 0; channel < channels; ++channel)
                for (int frame = 0; frame < longestCut; ++frame)
                    if (! juce::exactlyEqual (read.getSample (channel, frame), reference.getSample (channel, offset + frame)))
                        ++randomAccessMismatches;
        }
    }
    else
    {
        randomAccessMismatches = 1;
    }
    if (randomAccessMismatches != 0)
        std::cerr << "Out-of-order reads of the track differ from the continuous decode in "
                  << randomAccessMismatches << " samples.\n";

    struct PreviewCase
    {
        int frames;
        bool looping;
    };

    juce::Array<juce::var> results;
    bool everyCaseMatched = randomAccessMismatches == 0;
    for (const auto start : { boundary - 1, boundary, boundary + 1 })
    {
        for (const auto mode : { PreviewCase { longestCut, false }, PreviewCase { 4096, true }, PreviewCase { 4097, true } })
        {
            const cratesnip::FrameRange cut { start, start + mode.frames };
            const auto offset = static_cast<int> (start - firstStart);
            const auto mismatches = [&] (const juce::AudioBuffer<float>& actual, bool looping, bool quantized)
            {
                // Preview is rendered at the source rate. WAV readback includes 24-bit quantization.
                const auto tolerance = quantized ? 0.000002f : 0.0f;
                int count = 0;
                for (int channel = 0; channel < channels; ++channel)
                    for (int frame = 0; frame < actual.getNumSamples(); ++frame)
                    {
                        const auto position = looping ? frame % mode.frames : frame;
                        const auto sample = position < mode.frames ? reference.getSample (channel, offset + position) : 0.0f;
                        const auto expected = quantized ? juce::jlimit (-1.0f, 1.0f, sample) : sample;
                        if (! (std::abs (actual.getSample (channel, frame) - expected) <= tolerance))
                            ++count;
                    }
                return count;
            };

            int previewMismatches = 0, wavMismatches = 0;
            double attachMs = 0.0;
            juce::StringArray errors;
            const auto preparing = std::chrono::steady_clock::now();
            auto preview = cratesnip::openVerifiedPreview (formats, file, version, cut, mode.looping);
            const auto prepareMs = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - preparing).count();
            if (preview.source == nullptr || preview.source->getTotalLength() != mode.frames || preview.source->isLooping() != mode.looping)
            {
                errors.add ("Could not prepare the marked preview. " + preview.error);
            }
            else
            {
                cratesnip::BufferedPreview buffered (std::move (preview.source), readAhead);
                juce::AudioTransportSource transport;
                transport.prepareToPlay (blockSize, rate);
                const auto attaching = std::chrono::steady_clock::now();
                buffered.attachTo (transport);
                attachMs = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - attaching).count();
                transport.start();

                // Render across loop wraps and beyond the one-shot end. Use normal-sized device blocks.
                const auto audioFrames = mode.looping ? mode.frames * 2 : mode.frames;
                const auto renderFrames = ((audioFrames + blockSize - 1) / blockSize + 1) * blockSize;
                juce::AudioBuffer<float> playback (channels, renderFrames);
                for (int frame = 0; frame < renderFrames; frame += blockSize)
                    transport.getNextAudioBlock ({ &playback, frame, blockSize });

                previewMismatches = mismatches (playback, mode.looping, false);
                if (transport.isPlaying() != mode.looping)
                    errors.add ("The transport stopped unexpectedly or played past the one-shot end.");
            }

            juce::TemporaryFile output (".wav");
            const auto exporting = std::chrono::steady_clock::now();
            const auto saved = cratesnip::exportRegions (file, *version, { { cut, output.getFile().getFileName(), {} } },
                                                        output.getFile().getParentDirectory());
            const auto exportMs = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - exporting).count();
            if (saved.size() != 1 || saved.front().error.isNotEmpty())
            {
                errors.add ("Could not export the marked region.");
            }
            else
            {
                std::unique_ptr<juce::AudioFormatReader> wav (formats.createReaderFor (saved.front().file));
                juce::AudioBuffer<float> exported (channels, mode.frames);
                if (wav == nullptr || wav->lengthInSamples != mode.frames || wav->sampleRate != rate
                    || wav->numChannels != static_cast<unsigned int> (channels) || wav->bitsPerSample != 24
                    || ! wav->read (exported.getArrayOfWritePointers(), channels, 0, mode.frames))
                {
                    errors.add ("The exported WAV did not preserve the cut's format or length.");
                }
                else
                {
                    wavMismatches = mismatches (exported, false, true);
                }
            }

            juce::var record (new juce::DynamicObject);
            auto* row = record.getDynamicObject();
            row->setProperty ("StartFrame", start);
            row->setProperty ("Frames", mode.frames);
            row->setProperty ("Looping", mode.looping);
            row->setProperty ("PrepareMs", prepareMs);
            row->setProperty ("AttachMs", attachMs);
            row->setProperty ("ExportMs", exportMs);
            row->setProperty ("PreviewMismatches", previewMismatches);
            row->setProperty ("WavMismatches", wavMismatches);
            row->setProperty ("Error", errors.joinIntoString (" "));
            results.add (std::move (record));
            everyCaseMatched = everyCaseMatched && errors.isEmpty() && previewMismatches == 0 && wavMismatches == 0;
        }
    }

    std::cout << juce::JSON::toString (juce::var (results)) << '\n';
    return everyCaseMatched ? 0 : 1;
#else
    juce::ignoreUnused (mp3Path, nearEnd);
    std::cerr << "The MP3 decoder is unavailable.\n";
    return 1;
#endif
}

int benchmarkMp3Batch (const juce::String& mp3Path, const juce::String& outputPath, int iterations)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    const auto directory = juce::File::getCurrentWorkingDirectory();
    const auto source = directory.getChildFile (mp3Path);
    const auto folder = directory.getChildFile (outputPath);
    const cratesnip::SourceFileAccess fileAccess (source);
    const auto version = fileAccess.version();
    auto continuous = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (source));
    if (continuous == nullptr || continuous->getFormatName() != "MP3 file" || continuous->sampleRate < 32000
        || continuous->sampleRate > 48000 || continuous->numChannels == 0 || ! version || ! folder.isDirectory()
        || iterations < 1 || iterations > 20)
    {
        std::cerr << "Specify a standard-rate MP3 that JUCE can decode, an existing scratch directory, and 1-20 iterations.\n";
        return 1;
    }

    auto tagsSource = source.createInputStream();
    const auto gapless = tagsSource != nullptr ? cratesnip::readGaplessInfo (*tagsSource, source) : std::nullopt;
    const auto rate = static_cast<juce::int64> (continuous->sampleRate);
    const auto skip = gapless ? gapless->skipFrames : 0;
    auto length = continuous->lengthInSamples - skip;
    if (gapless && gapless->lengthFrames)
    {
        const auto recorded = *gapless->lengthFrames;
        const auto trimmed = recorded < 0 ? continuous->lengthInSamples + recorded : recorded;
        if (trimmed > 0)
            length = juce::jmin (length, trimmed);
    }

    if (length < 6 * rate)
    {
        std::cerr << "The MP3 needs at least six seconds of audio.\n";
        return 1;
    }

    const auto cutLength = static_cast<int> (rate / 10);
    const auto stride = rate / 4;
    const auto early = rate;
    const auto late = length - 3 * rate;

    // Write the reference from frame zero in one continuous pass. Keeping the priming
    // in this WAV avoids making the reference decoder seek, including for its first sample.
    juce::TemporaryFile referenceFile (folder.getChildFile ("continuous.wav"));
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = referenceFile.getFile().createOutputStream();
    const auto channels = static_cast<int> (continuous->numChannels);
    auto options = juce::AudioFormatWriterOptions().withSampleRate (continuous->sampleRate)
                       .withNumChannels (channels).withBitsPerSample (24);
    auto writer = wav.createWriterFor (stream, options);
    if (writer == nullptr || ! writer->writeFromAudioReader (*continuous, 0, skip + late + 9 * stride + cutLength))
    {
        std::cerr << "Could not continuously decode the benchmark reference.\n";
        return 1;
    }

    writer.reset();
    auto reference = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (referenceFile.getFile()));
    if (reference == nullptr)
    {
        std::cerr << "Could not reopen the benchmark reference WAV.\n";
        return 1;
    }

    const auto startsAt = [stride] (juce::int64 start)
    {
        std::vector<juce::int64> starts;
        for (int i = 0; i < 10; ++i)
            starts.push_back (start + i * stride);
        return starts;
    };
    const auto nearStart = startsAt (early);
    const auto nearEnd = startsAt (late);
    const std::vector<juce::int64> overlapping { late + 3 * stride / 5, early, late + stride / 5, late,
                                                early + stride / 5, late + stride / 5, early + 2 * stride / 5 };
    // The first cut starts where few frames precede it to prime the decoder. The second must still seek.
    const std::vector<juce::int64> farApart { 6000, late };

    juce::Array<juce::var> rows;
    const auto exportBatch = [&] (const juce::String& batch, int iteration, const std::vector<juce::int64>& starts)
    {
        std::vector<cratesnip::Region> cuts;
        for (const auto start : starts)
        {
            const auto name = batch + "-" + juce::String (iteration) + "-" + juce::String (cuts.size() + 1) + ".wav";
            cuts.push_back ({ { start, start + cutLength }, name, {} });
        }

        const auto before = std::chrono::steady_clock::now();
        const auto exported = cratesnip::exportRegions (source, *version, cuts, folder);
        const auto seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - before).count();

        juce::String error;
        juce::int64 samplesChecked = 0, mismatches = 0;
        float maximumDifference = 0.0f;
        juce::AudioBuffer<float> expected (channels, cutLength), actual (channels, cutLength);
        if (exported.size() != cuts.size())
            error = "Unexpected number of export results.";

        for (size_t i = 0; i < cuts.size() && error.isEmpty(); ++i)
        {
            const auto& cut = cuts[i];
            const auto& result = exported[i];
            if (result.error.isNotEmpty() || result.file.getFileName() != cut.suggestedFilename)
            {
                error = cut.suggestedFilename + " did not export in order. " + result.error;
                break;
            }

            auto output = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (result.file));
            if (output == nullptr || output->lengthInSamples != cutLength || output->sampleRate != reference->sampleRate
                || output->numChannels != reference->numChannels || output->bitsPerSample != 24
                || ! output->read (actual.getArrayOfWritePointers(), channels, 0, cutLength)
                || ! reference->read (expected.getArrayOfWritePointers(), channels, skip + cut.frames.getStart(), cutLength))
            {
                error = "Unexpected WAV format or samples in " + cut.suggestedFilename;
                break;
            }

            for (int channel = 0; channel < channels; ++channel)
                for (int frame = 0; frame < cutLength; ++frame)
                {
                    const auto difference = std::abs (actual.getSample (channel, frame) - expected.getSample (channel, frame));
                    maximumDifference = juce::jmax (maximumDifference, difference);
                    ++samplesChecked;
                    if (difference != 0.0f)
                        ++mismatches;
                }
        }

        juce::var record (new juce::DynamicObject);
        auto* row = record.getDynamicObject();
        row->setProperty ("Batch", batch);
        row->setProperty ("Trial", iteration);
        row->setProperty ("Seconds", seconds);
        row->setProperty ("Cuts", static_cast<int> (cuts.size()));
        row->setProperty ("SamplesChecked", samplesChecked);
        row->setProperty ("MismatchedSamples", mismatches);
        row->setProperty ("MaxDifference", static_cast<double> (maximumDifference));
        row->setProperty ("Error", error);
        rows.add (record);
    };

    for (int iteration = 1; iteration <= iterations; ++iteration)
    {
        exportBatch ("near-start", iteration, nearStart);
        exportBatch ("near-end", iteration, nearEnd);
        exportBatch ("far-apart", iteration, farApart);
    }
    exportBatch ("overlap-and-reorder", 1, overlapping);

    std::cout << juce::JSON::toString (juce::var (rows)) << '\n';
    return 0;
}

namespace
{

class LoopEditDeadline final : private juce::Timer
{
public:
    LoopEditDeadline() { startTimer (5000); }

private:
    void timerCallback() override
    {
        stopTimer();
        juce::MessageManager::getInstance()->stopDispatchLoop();
    }
};

bool checkShortLoopEdits (const juce::File& file, const cratesnip::SourceVersion& version, juce::int64 start,
                          const juce::AudioBuffer<float>& reference, juce::TimeSliceThread& readAhead)
{
    const juce::ScopedJuceInitialiser_GUI gui;
    constexpr int blockSize = 512;
    const cratesnip::FrameRange first { start + 83, start + 91 }, latest { start + 89, start + 102 };
    auto* messages = juce::MessageManager::getInstance();
    std::unique_ptr<cratesnip::BufferedPreview> playing;
    juce::AudioTransportSource transport;
    transport.prepareToPlay (blockSize, 44100);
    std::shared_ptr<const cratesnip::PreviewPcmWindow> firstWindow;
    int delivered = 0;
    bool matched = true, uiTick = false;

    std::optional<cratesnip::Mp3PreviewLoader> loader;
    loader.emplace ([&] (cratesnip::FrameRange frames, bool looping, cratesnip::VerifiedPreview prepared)
    {
        const auto expected = delivered == 0 ? first : latest;
        const auto expectedLoop = delivered++ < 2;
        if (frames != expected || looping != expectedLoop || prepared.source == nullptr
            || prepared.source->isLooping() != looping || (looping && prepared.loopCache == nullptr))
        {
            matched = false;
            messages->stopDispatchLoop();
            return;
        }

        auto next = std::make_unique<cratesnip::BufferedPreview> (std::move (prepared.source), readAhead);
        next->attachTo (transport);
        playing = std::move (next);
        transport.start();
        juce::AudioBuffer<float> output (reference.getNumChannels(), blockSize);
        transport.getNextAudioBlock ({ &output, 0, blockSize });
        for (int channel = 0; channel < output.getNumChannels(); ++channel)
            for (int i = 0; i < blockSize; ++i)
            {
                const auto referenceFrame = static_cast<int> (frames.getStart() - start + i % frames.getLength());
                const auto sample = ! looping && i >= frames.getLength() ? 0.0f : reference.getSample (channel, referenceFrame);
                matched = matched && std::abs (output.getSample (channel, i) - sample) <= 0.000002f;
            }

        if (delivered == 1)
        {
            firstWindow = std::move (prepared.loopCache);
            loader->request (file, version, { start + 2, start + 3 }, true);
            loader->request (file, version, latest, true);
            matched = matched && transport.isPlaying() && transport.getTotalLength() == first.getLength();
            return;
        }

        if (delivered == 2)
        {
            matched = matched && prepared.loopCache == firstWindow;
            loader->request (file, version, latest, true);
            loader->request (file, version, latest, false);
            return;
        }

        matched = matched && ! transport.isPlaying();
        messages->stopDispatchLoop();
    });

    if (! juce::MessageManager::callAsync ([&] { uiTick = loader->isPending(); }))
        return false;

    loader->request (file, version, { start, start + 1 }, true);
    loader->cancel();
    loader->request (file, version, { start + 13, start + 45 }, true);
    loader->request (file, version, first, true);

    const LoopEditDeadline deadline;
    messages->runDispatchLoop();
    return matched && uiTick && delivered == 3;
}

} // namespace

int benchmarkMp3Loops (const juce::String& mp3Path, int iterations)
{
    constexpr int blockSize = 512;
    constexpr int channels = 2;
    constexpr double rate = 44100;
    constexpr juce::int64 start = 93000;
    constexpr int longestLoop = 512;
    constexpr float tolerance = 0.000002f;

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (mp3Path);
    const auto version = cratesnip::SourceFileAccess (file).version();
    auto rawReader = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (file));
    auto metadata = file.createInputStream();
    if (iterations < 1 || iterations > 20 || ! version || rawReader == nullptr || metadata == nullptr
        || rawReader->getFormatName() != "MP3 file" || rawReader->sampleRate != rate || rawReader->numChannels != channels)
    {
        std::cerr << "Specify a stereo 44.1 kHz MP3 and an iteration count from 1 to 20.\n";
        return 1;
    }

    const auto playable = cratesnip::realAudioRange (*rawReader, cratesnip::readGaplessInfo (*metadata, file));
    juce::AudioBuffer<float> reference (channels, longestLoop);
    if (playable.getLength() < start + longestLoop
        || ! readSequentialCut (*rawReader, { playable.getStart() + start, playable.getStart() + start + longestLoop }, reference))
    {
        std::cerr << "Could not decode the short loop reference from frame zero.\n";
        return 1;
    }

    juce::TimeSliceThread readAhead ("Short loop benchmark");
    if (! readAhead.startThread())
    {
        std::cerr << "Could not start the preview reader thread.\n";
        return 1;
    }

    constexpr auto milliseconds = [] (auto duration) { return std::chrono::duration<double, std::milli> (duration).count(); };
    juce::Array<juce::var> results;
    bool allMatch = true;
    for (const int frames : { 1, 8, 32, longestLoop })
    {
        for (int trial = 1; trial <= iterations; ++trial)
        {
            const auto before = std::chrono::steady_clock::now();
            auto preview = cratesnip::openVerifiedPreview (formats, file, version, { start, start + frames }, true);
            if (preview.source == nullptr)
            {
                std::cerr << "Could not open the marked loop. " << preview.error << '\n';
                return 1;
            }
            cratesnip::BufferedPreview buffered (std::move (preview.source), readAhead);
            juce::AudioTransportSource transport;
            transport.prepareToPlay (blockSize, rate);

            const auto attaching = std::chrono::steady_clock::now();
            buffered.attachTo (transport);
            const auto attached = std::chrono::steady_clock::now();

            // Render several callbacks across loop boundaries at the device sample rate.
            juce::AudioBuffer<float> output (channels, blockSize * 4);
            const bool ready = transport.isLooping() && transport.getTotalLength() == frames;
            transport.start();

            int mismatched = 0;
            float maximumDifference = 0.0f;
            bool repeats = ready;
            if (ready)
            {
                for (int offset = 0; offset < blockSize * 4; offset += blockSize)
                    transport.getNextAudioBlock ({ &output, offset, blockSize });

                for (int channel = 0; channel < channels; ++channel)
                    for (int i = 0; i < blockSize * 4; ++i)
                    {
                        const auto sample = output.getSample (channel, i);
                        const auto difference = std::abs (sample - reference.getSample (channel, i % frames));
                        if (std::isfinite (difference))
                            maximumDifference = juce::jmax (maximumDifference, difference);
                        if (! (difference <= tolerance))
                            ++mismatched;
                        repeats = repeats && std::abs (sample - output.getSample (channel, i % frames)) <= tolerance;
                    }
            }

            juce::var record (new juce::DynamicObject);
            auto* row = record.getDynamicObject();
            row->setProperty ("Frames", frames);
            row->setProperty ("Trial", trial);
            row->setProperty ("SetupMs", milliseconds (attached - before));
            row->setProperty ("AttachMs", milliseconds (attached - attaching));
            row->setProperty ("Ready", ready);
            row->setProperty ("Playing", transport.isPlaying());
            row->setProperty ("Repeats", repeats);
            row->setProperty ("SamplesChecked", ready ? channels * blockSize * 4 : 0);
            row->setProperty ("MismatchedSamples", mismatched);
            row->setProperty ("MaxDifference", static_cast<double> (maximumDifference));
            results.add (std::move (record));
            allMatch = allMatch && ready && transport.isPlaying() && repeats && mismatched == 0;
        }
    }

    std::cout << juce::JSON::toString (juce::var (results)) << '\n';
    if (! checkShortLoopEdits (file, *version, start, reference, readAhead))
    {
        std::cerr << "MP3 preview preparation did not apply the latest bounds and mode or reuse the nearby PCM window.\n";
        return 1;
    }
    return allMatch ? 0 : 1;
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
