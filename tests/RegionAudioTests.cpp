#include "RegionAudio.h"
#include "RegionExport.h"
#include "RegionPreview.h"
#include "StereoDownmix.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <functional>
#include <iostream>
#include <string>

namespace
{
std::unique_ptr<juce::AudioFormatReader> openWav (const juce::File& file)
{
    juce::WavAudioFormat wav;
    auto stream = file.createInputStream();
    return stream != nullptr ? std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (stream.release(), true))
                             : nullptr;
}

class ReplaceOnDecoderOpen final : public juce::WavAudioFormat
{
public:
    explicit ReplaceOnDecoderOpen (std::function<void()> replace) : replaceFile (std::move (replace)) {}

    bool canHandleFile (const juce::File& file) override
    {
        if (! juce::WavAudioFormat::canHandleFile (file))
            return false;

        // A path-based reader would open the replacement after this format check.
        replaceFile();
        return true;
    }

private:
    std::function<void()> replaceFile;
};

bool near (float actual, float expected)
{
    return std::abs (actual - expected) < 0.000001f;
}

void testOneShotPreviewTail (const std::function<void (bool, const char*)>& check)
{
    constexpr int blockSize = 512;
    constexpr double sourceRate = 48000;
    constexpr int cutStart = 7;
    constexpr std::array impulses { 0.5f, 0.625f, 0.75f };

    juce::TemporaryFile file (".wav");
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> sink = file.getFile().createOutputStream();
    auto writer = wav.createWriterFor (sink, juce::AudioFormatWriterOptions()
                                                .withSampleRate (sourceRate)
                                                .withNumChannels (2)
                                                .withBitsPerSample (24));
    juce::AudioBuffer<float> samples (2, cutStart + blockSize + 4);
    samples.clear();
    for (int offset = 0; offset < static_cast<int> (impulses.size()); ++offset)
    {
        samples.setSample (0, cutStart + blockSize + offset, impulses[static_cast<size_t> (offset)]);
        samples.setSample (1, cutStart + blockSize + offset, -impulses[static_cast<size_t> (offset)]);
    }
    samples.setSample (0, cutStart + blockSize + 3, 0.875f);
    if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples()))
    {
        check (false, "write the one-shot preview fixture");
        return;
    }
    writer.reset();

    juce::TimeSliceThread readAhead ("One-shot preview test");
    if (! readAhead.startThread())
    {
        check (false, "start the one-shot preview reader thread");
        return;
    }

    struct Playback
    {
        int length;
        double rate;
        int blocksBeforeEnd;
    };
    constexpr std::array cases { Playback { 513, sourceRate, 1 }, Playback { 514, sourceRate, 1 },
                                 Playback { 515, sourceRate, 1 }, Playback { 515, 96000, 2 } };
    for (auto [length, outputRate, blocksBeforeEnd] : cases)
    {
        auto input = cratesnip::makePreviewSource (openWav (file.getFile()), { cutStart, cutStart + length }, false);
        if (input == nullptr)
        {
            check (false, "open a one-shot preview across the block boundary");
            continue;
        }

        cratesnip::BufferedPreview preview (std::move (input), readAhead);
        juce::AudioTransportSource transport;
        transport.prepareToPlay (blockSize, outputRate);
        preview.attachTo (transport);
        transport.start();

        const auto lastBlockStart = blocksBeforeEnd * blockSize;
        juce::AudioBuffer<float> output (2, lastBlockStart + blockSize);
        for (int offset = 0; offset < lastBlockStart; offset += blockSize)
            transport.getNextAudioBlock ({ &output, offset, blockSize });
        check (transport.isPlaying(), "one-shot transport remains playing before the last marked frame");
        transport.getNextAudioBlock ({ &output, lastBlockStart, blockSize });

        if (outputRate == sourceRate)
        {
            const auto impulse = impulses[static_cast<size_t> (length - blockSize - 1)];
            check (near (output.getSample (0, length - 1), impulse)
                   && near (output.getSample (1, length - 1), -impulse),
                   ("one-shot preview plays the last marked sample of a " + std::to_string (length) + "-frame cut").c_str());
            check (output.getMagnitude (length, output.getNumSamples() - length) == 0.0f,
                   "one-shot preview is silent after the last marked frame");
        }
        else
        {
            check (output.getMagnitude (lastBlockStart, blockSize) > 0.1f,
                   "one-shot preview plays the final block when converting 48 kHz to 96 kHz");
        }
        check (! transport.isPlaying(), "one-shot preview stops after rendering the final block");
    }
}

#if JUCE_USE_FLAC
void testTruncatedFlacExport (const juce::File& folder, const std::function<void (bool, const char*)>& check)
{
    constexpr int frames = 196608;
    constexpr int silenceStart = 8192;
    constexpr int silenceFrames = 4096;
    juce::TemporaryFile complete (".flac"), truncated (".flac");

    juce::FlacAudioFormat flac;
    std::unique_ptr<juce::OutputStream> sink = complete.getFile().createOutputStream();
    auto writer = flac.createWriterFor (sink, juce::AudioFormatWriterOptions()
                                                 .withSampleRate (48000)
                                                 .withNumChannels (1)
                                                 .withBitsPerSample (16));
    juce::AudioBuffer<float> samples (1, frames);
    juce::Random noise (12345);
    for (int frame = 0; frame < frames; ++frame)
        samples.setSample (0, frame, (noise.nextFloat() - 0.5f) * 0.8f);
    samples.clear (0, silenceStart, silenceFrames);
    if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (samples, 0, frames))
    {
        check (false, "write deterministic FLAC fixture");
        return;
    }
    writer.reset();

    juce::MemoryBlock data;
    if (! complete.getFile().loadFileAsData (data)
        || ! truncated.getFile().replaceWithData (data.getData(), data.getSize() / 2))
    {
        check (false, "truncate FLAC while preserving its original header");
        return;
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    auto declared = std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (truncated.getFile()));
    check (declared != nullptr && declared->lengthInSamples == frames,
           "truncated FLAC still declares all the original frames");
    declared.reset();

    const auto completeVersion = cratesnip::SourceFileAccess (complete.getFile()).version();
    const auto truncatedVersion = cratesnip::SourceFileAccess (truncated.getFile()).version();
    if (! completeVersion || ! truncatedVersion)
    {
        check (false, "capture FLAC fixture versions");
        return;
    }

    const auto silence = cratesnip::exportRegions (complete.getFile(), *completeVersion,
                                                    { { { silenceStart, silenceStart + silenceFrames },
                                                        "flac-silence.wav", {} } }, folder);
    if (silence.size() == 1 && silence.front().error.isEmpty())
    {
        auto rendered = openWav (silence.front().file);
        juce::AudioBuffer<float> output (1, silenceFrames);
        check (rendered != nullptr && rendered->lengthInSamples == silenceFrames
               && rendered->read (output.getArrayOfWritePointers(), 1, 0, silenceFrames)
               && output.getMagnitude (0, 0, silenceFrames) == 0,
               "a complete FLAC exports genuine silence at the requested length");
        rendered.reset();
        silence.front().file.deleteFile();
    }
    else
    {
        check (false, "a complete FLAC exports a genuinely silent cut");
    }

    const std::vector<cratesnip::Region> cuts {
        { { frames - 4096, frames }, "flac-missing.wav", {} },
        { { 0, frames }, "flac-crossing-eof.wav", {} },
        { { 0, 4096 }, "flac-available.wav", {} }
    };
    const auto results = cratesnip::exportRegions (truncated.getFile(), *truncatedVersion, cuts, folder);
    const auto rejected = [&] (size_t index)
    {
        return results.size() == cuts.size() && results[index].error.contains ("FLAC")
            && results[index].file == juce::File() && ! folder.getChildFile (cuts[index].suggestedFilename).exists();
    };
    check (rejected (0), "missing FLAC frames fail export and publish no WAV");
    check (rejected (1), "FLAC failure after writing valid audio publishes no partial WAV");

    if (results.size() == cuts.size() && results[2].error.isEmpty())
    {
        auto rendered = openWav (results[2].file);
        juce::AudioBuffer<float> output (1, 4096);
        check (rendered != nullptr && rendered->lengthInSamples == output.getNumSamples()
               && rendered->read (output.getArrayOfWritePointers(), 1, 0, output.getNumSamples())
               && output.getMagnitude (0, 0, output.getNumSamples()) > 0.3f,
               "a complete early cut still exports from a truncated FLAC");
        check (folder.getNumberOfChildFiles (juce::File::findFiles) == 1,
               "failed FLAC cuts leave no temporary WAVs");
    }
    else
    {
        check (false, "a complete early cut still exports from a truncated FLAC");
    }

    for (const auto& result : results)
        if (result.file != juce::File())
            result.file.deleteFile();
}
#endif

void testTruncatedAiffExport (const juce::File& folder, const std::function<void (bool, const char*)>& check)
{
    constexpr int frames = 24;
    constexpr int availableFrames = 8;
    constexpr int channels = 2;
    constexpr int bitDepth = 24;
    constexpr int sampleRate = 48000;
    juce::TemporaryFile complete (".aiff"), truncated (".aiff"), shortChunk (".aiff");

    juce::AiffAudioFormat aiff;
    std::unique_ptr<juce::OutputStream> sink = complete.getFile().createOutputStream();
    auto writer = aiff.createWriterFor (sink, juce::AudioFormatWriterOptions()
                                                 .withSampleRate (sampleRate)
                                                 .withNumChannels (channels)
                                                 .withBitsPerSample (bitDepth));
    juce::AudioBuffer<float> samples (channels, frames);
    for (int frame = 0; frame < frames; ++frame)
    {
        const auto sample = static_cast<float> (frame + 1) / 32.0f;
        samples.setSample (0, frame, sample);
        samples.setSample (1, frame, -sample);
    }
    if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (samples, 0, frames))
    {
        check (false, "write 24-bit stereo AIFF fixture");
        return;
    }
    writer.reset();

    // The writer places the sound data last. Retain one channel's sample from the next frame.
    constexpr size_t bytesPerSample = bitDepth / 8;
    constexpr size_t bytesToRemove = (frames - availableFrames) * channels * bytesPerSample - bytesPerSample;
    juce::MemoryBlock data;
    if (! complete.getFile().loadFileAsData (data) || data.getSize() <= bytesToRemove
        || ! truncated.getFile().replaceWithData (data.getData(), data.getSize() - bytesToRemove))
    {
        check (false, "truncate AIFF sound data while preserving its header and a partial frame");
        return;
    }

    // Build a second fixture whose chunk headers fit the stream, with a sound offset,
    // an incomplete final frame, and a metadata chunk outside the sound data.
    constexpr size_t soundChunk = 38;
    constexpr size_t soundStart = soundChunk + 16;
    constexpr int soundOffset = 4;
    constexpr size_t soundBytes = availableFrames * channels * bytesPerSample + bytesPerSample;
    constexpr auto soundChunkBytes = static_cast<int> (8 + soundOffset + soundBytes);
    const auto* bytes = static_cast<const char*> (data.getData());
    if (data.getSize() != soundStart + frames * channels * bytesPerSample
        || std::memcmp (bytes + soundChunk, "SSND", 4) != 0)
    {
        check (false, "locate the sound data in the generated AIFF file");
        return;
    }

    juce::MemoryOutputStream shortFile;
    shortFile.write (bytes, soundChunk + 4);
    shortFile.writeIntBigEndian (soundChunkBytes);
    shortFile.writeIntBigEndian (soundOffset);
    shortFile.writeIntBigEndian (0);
    shortFile.writeRepeatedByte (0, soundOffset);
    shortFile.write (bytes + soundStart, soundBytes);
    shortFile.writeRepeatedByte (0, soundChunkBytes & 1);
    shortFile.write ("ANNO", 4);
    shortFile.writeIntBigEndian (8);
    shortFile.write ("metadata", 8);
    if (! shortFile.setPosition (4) || ! shortFile.writeIntBigEndian (static_cast<int> (shortFile.getDataSize() - 8))
        || ! shortChunk.getFile().replaceWithData (shortFile.getData(), shortFile.getDataSize()))
    {
        check (false, "write AIFF fixture with short sound data and trailing metadata");
        return;
    }

    const auto completeVersion = cratesnip::SourceFileAccess (complete.getFile()).version();
    const auto truncatedVersion = cratesnip::SourceFileAccess (truncated.getFile()).version();
    const auto shortChunkVersion = cratesnip::SourceFileAccess (shortChunk.getFile()).version();
    if (! completeVersion || ! truncatedVersion || ! shortChunkVersion)
    {
        check (false, "capture truncated AIFF fixture versions");
        return;
    }

    const auto preservesSamples = [&] (const cratesnip::ExportResult& result, cratesnip::FrameRange cut)
    {
        if (result.error.isNotEmpty())
            return false;

        const auto count = static_cast<int> (cut.getLength());
        auto rendered = openWav (result.file);
        juce::AudioBuffer<float> output (channels, count);
        if (rendered == nullptr || rendered->lengthInSamples != count || rendered->numChannels != channels
            || ! rendered->read (output.getArrayOfWritePointers(), channels, 0, count))
            return false;

        for (int channel = 0; channel < channels; ++channel)
            for (int offset = 0; offset < count; ++offset)
                if (! near (output.getSample (channel, offset),
                            samples.getSample (channel, static_cast<int> (cut.getStart()) + offset)))
                    return false;

        return true;
    };

    const std::vector<cratesnip::Region> cuts {
        { { availableFrames + 1, availableFrames + 5 }, "aiff-missing.wav", {} },
        { { availableFrames - 2, availableFrames + 2 }, "aiff-crossing-eof.wav", {} }
    };
    const auto originalFileCount = folder.getNumberOfChildFiles (juce::File::findFiles);
    const auto results = cratesnip::exportRegions (truncated.getFile(), *truncatedVersion, cuts, folder);
    const auto reportsTruncation = [] (const cratesnip::ExportResult& result)
    {
        return result.file == juce::File() && result.error.containsIgnoreCase ("AIFF")
            && result.error.containsIgnoreCase ("truncat");
    };
    check (results.size() == cuts.size() && reportsTruncation (results[0]),
           "missing AIFF frames report truncation and publish no WAV");
    check (results.size() == cuts.size() && reportsTruncation (results[1]),
           "crossing the physical AIFF end reports truncation and publishes no WAV");
    check (folder.getNumberOfChildFiles (juce::File::findFiles) == originalFileCount,
           "failed AIFF cuts leave no temporary WAVs");

    const cratesnip::FrameRange available { availableFrames - 4, availableFrames };
    const auto bounded = cratesnip::exportRegions (shortChunk.getFile(), *shortChunkVersion,
                                                    { { { availableFrames, availableFrames + 1 }, "aiff-partial-frame.wav", {} },
                                                      { available, "aiff-available.wav", {} } }, folder);
    check (bounded.size() == 2 && reportsTruncation (bounded[0]), "AIFF padding and metadata cannot complete a missing audio frame");
    check (bounded.size() == 2 && preservesSamples (bounded[1], available),
           "available audio still exports through the last complete AIFF frame");
    check (folder.getNumberOfChildFiles (juce::File::findFiles) == originalFileCount + 1,
           "only the valid cut from the AIFF with short sound data is published");

    const auto intact = cratesnip::exportRegions (complete.getFile(), *completeVersion,
                                                   { { cuts[1].frames, "aiff-intact.wav", {} } }, folder);
    check (intact.size() == 1 && preservesSamples (intact.front(), cuts[1].frames),
           "the same cut from the intact AIFF exports with the expected samples");

    for (const auto& batch : { &results, &bounded, &intact })
        for (const auto& result : *batch)
            if (result.file != juce::File())
                result.file.deleteFile();
}

#if JUCE_USE_MP3AUDIOFORMAT
void testTruncatedMp3Export (const juce::File& folder, const std::function<void (bool, const char*)>& check)
{
    // Silent 44.1 kHz, 128 kbps frames. The Info header still records the length before truncation.
    constexpr int frameBytes = 417, recordedFrames = 1000, remainingFrames = 500;
    juce::MemoryBlock data ((remainingFrames + 1) * frameBytes + frameBytes / 2, true);
    auto* bytes = static_cast<juce::uint8*> (data.getData());
    for (size_t offset = 0; offset < data.getSize(); offset += frameBytes)
    {
        const juce::uint8 header[] { 0xff, 0xfb, 0x90, 0x00 };
        std::copy_n (header, 4, bytes + offset);
    }
    const juce::uint8 info[] { 'I', 'n', 'f', 'o', 0, 0, 0, 1, 0, 0, recordedFrames >> 8, recordedFrames & 0xff };
    std::copy_n (info, sizeof (info), bytes + 36);

    juce::TemporaryFile source (".mp3");
    check (source.getFile().replaceWithData (data.getData(), data.getSize()), "write truncated MP3 fixture");
    const auto version = cratesnip::SourceFileAccess (source.getFile()).version();
    if (! version)
    {
        check (false, "capture truncated MP3 version");
        return;
    }

    constexpr juce::int64 available = remainingFrames * 1152;
    const std::vector<cratesnip::Region> cuts {
        { { 900 * 1152, 900 * 1152 + 4410 }, "mp3-missing.wav", {} },
        { { 44100, 48510 }, "mp3-early.wav", {} },
        { { available - 20000, available + 20000 }, "mp3-crossing-end.wav", {} },
        { { available - 30000, available - 10000 }, "mp3-overlapping.wav", {} },
        { { recordedFrames * 1152, recordedFrames * 1152 + 100 }, "mp3-out-of-range.wav", {} },
        { { available - 500, available }, "mp3-last-complete.wav", {} },
        { { available, available + 500 }, "mp3-incomplete-frame.wav", {} }
    };
    const auto results = cratesnip::exportRegions (source.getFile(), *version, cuts, folder);
    check (results.size() == cuts.size(), "one result for each cut from a truncated MP3");
    if (results.size() == cuts.size())
    {
        const auto length = [] (const cratesnip::ExportResult& result)
        {
            const auto wav = result.error.isEmpty() ? openWav (result.file) : nullptr;
            return wav != nullptr ? wav->lengthInSamples : 0;
        };
        check (length (results[1]) == 4410, "a readable MP3 cut exports beside an unreadable one");
        check (length (results[3]) == 20000, "a readable MP3 cut exports when it overlaps an unreadable one");
        check (results[0].error == "Could not decode the selected MP3 audio." && results[2].error == results[0].error,
               "only MP3 cuts that reach the missing audio report a decode error");
        check (results[4].error == "Could not read the selected region.", "an MP3 cut outside the track is reported as unreadable");
        check (length (results[5]) == 500, "an MP3 cut can end at the last complete frame");
        check (results[6].error.isNotEmpty() && results[6].file == juce::File(),
               "a cut inside an incomplete final MP3 frame cannot export synthesized samples");
    }
    for (const auto& result : results)
        if (result.file != juce::File())
            result.file.deleteFile();

    const auto unreadable = cratesnip::exportRegions (source.getFile(), *version, { cuts[0] }, folder);
    check (unreadable.size() == 1 && unreadable[0].error.isNotEmpty() && unreadable[0].file == juce::File(),
           "an unreadable MP3 cut on its own exports nothing");
}
#endif

void testUnlabeledSurroundExport (const std::function<void (bool, const char*)>& check)
{
    const auto checkFormat = [&] (juce::AudioFormat& format)
    {
        for (const auto channels : { 7, 8 })
        {
            constexpr int frames = 16;
            const auto label = juce::String (channels) + "-channel " + format.getFormatName();
            juce::TemporaryFile source (format.getFileExtensions()[0]), target (".wav");
            std::unique_ptr<juce::OutputStream> sink = source.getFile().createOutputStream();
            auto writer = format.createWriterFor (sink, juce::AudioFormatWriterOptions()
                                                           .withSampleRate (48000)
                                                           .withNumChannels (channels)
                                                           .withBitsPerSample (24)
                                                           .withChannelLayout (juce::AudioChannelSet::discreteChannels (channels)));
            juce::AudioBuffer<float> samples (channels, frames);
            for (int channel = 0; channel < channels; ++channel)
                for (int frame = 0; frame < frames; ++frame)
                    samples.setSample (channel, frame, static_cast<float> (channel + 1) / 16.0f
                                                      + static_cast<float> (frame) / 1024.0f);

            if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (samples, 0, frames))
            {
                check (false, ("write " + label + " fixture").toRawUTF8());
                continue;
            }
            writer.reset();

            auto stream = source.getFile().createInputStream();
            std::unique_ptr<juce::AudioFormatReader> reader (stream != nullptr ? format.createReaderFor (stream.release(), true)
                                                                               : nullptr);
            check (reader != nullptr && reader->metadataValues.getValue ("ChannelMask", {}).isEmpty(),
                   ("source has no stored speaker mask for " + label).toRawUTF8());

            const cratesnip::FrameRange region { 2, 10 };
            const auto result = cratesnip::exportRegion (std::move (reader), region, target.getFile());
            auto rendered = result.error.isEmpty() ? openWav (result.file) : nullptr;
            check (rendered != nullptr && rendered->metadataValues.getValue ("ChannelMask", {}) == "0"
                   && rendered->getChannelLayout() == juce::AudioChannelSet::discreteChannels (channels),
                   ("export explicit zero speaker mask for " + label).toRawUTF8());

            bool matches = rendered != nullptr && static_cast<int> (rendered->numChannels) == channels
                           && rendered->lengthInSamples == region.getLength();
            if (matches)
            {
                juce::AudioBuffer<float> exported (channels, static_cast<int> (region.getLength()));
                matches = rendered->read (&exported, 0, exported.getNumSamples(), 0, true, true);
                const auto start = static_cast<int> (region.getStart());
                for (int channel = 0; matches && channel < channels; ++channel)
                    for (int frame = 0; frame < exported.getNumSamples(); ++frame)
                        matches = matches && near (exported.getSample (channel, frame), samples.getSample (channel, frame + start));
            }
            if (matches && format.getFormatName() == juce::WavAudioFormat().getFormatName())
            {
                auto before = cratesnip::makePreviewSource (openWav (source.getFile()), region, false);
                auto after = cratesnip::makePreviewSource (openWav (result.file), { 0, region.getLength() }, false);
                bool sameMix = before != nullptr && after != nullptr;
                if (sameMix)
                {
                    juce::AudioBuffer<float> original (2, 8), saved (2, 8);
                    before->getNextAudioBlock ({ &original, 0, 8 });
                    after->getNextAudioBlock ({ &saved, 0, 8 });
                    for (int side = 0; side < 2; ++side)
                        for (int frame = 0; frame < 8; ++frame)
                            sameMix = sameMix && near (original.getSample (side, frame), saved.getSample (side, frame));
                }
                check (sameMix, "unlabeled WAVs have the same stereo preview before and after export");
            }
            rendered.reset();
            if (result.file.existsAsFile())
                result.file.deleteFile();
            check (matches, ("preserve samples and channel order for " + label).toRawUTF8());
        }
    };

    juce::AiffAudioFormat aiff;
    juce::WavAudioFormat wav;
    checkFormat (aiff);
    checkFormat (wav);
}

void testAiffSampleDepth (const juce::File& folder, const std::function<void (bool, const char*)>& check)
{
    constexpr int frames = 16;
    constexpr int sampleScale = 1 << 26;
    juce::TemporaryFile supported (".aiff"), unsupported (".aiff");

    juce::AiffAudioFormat aiff;
    std::unique_ptr<juce::OutputStream> sink = supported.getFile().createOutputStream();
    auto writer = aiff.createWriterFor (sink, juce::AudioFormatWriterOptions()
                                                 .withSampleRate (48000)
                                                 .withNumChannels (1)
                                                 .withBitsPerSample (24));
    std::array<int, frames> samples {};
    for (int frame = 0; frame < frames; ++frame)
        samples[static_cast<size_t> (frame)] = (frame - 8) * sampleScale;
    const int* channels[] = { samples.data(), nullptr };
    if (writer == nullptr || ! writer->write (channels, frames))
    {
        check (false, "write 24-bit big-endian AIFF fixture");
        return;
    }
    writer.reset();

    // The writer puts COMM first. Its sample size follows the channel and frame counts.
    constexpr auto sampleSizeOffset = 12 + 8 + 2 + 4;
    juce::MemoryBlock data;
    if (! supported.getFile().loadFileAsData (data) || data.getSize() < sampleSizeOffset + 2
        || std::memcmp (static_cast<const char*> (data.getData()) + 8, "AIFFCOMM", 8) != 0
        || juce::ByteOrder::bigEndianShort (static_cast<const char*> (data.getData()) + sampleSizeOffset) != 24)
    {
        check (false, "locate the sample size in the generated AIFF COMM chunk");
        return;
    }

    // The PCM already has zero padding in its low four bits.
    data[sampleSizeOffset + 1] = 20;
    if (! unsupported.getFile().replaceWithData (data.getData(), data.getSize()))
    {
        check (false, "write the 20-bit AIFF fixture");
        return;
    }

    const auto supportedVersion = cratesnip::SourceFileAccess (supported.getFile()).version();
    const auto unsupportedVersion = cratesnip::SourceFileAccess (unsupported.getFile()).version();
    if (! supportedVersion || ! unsupportedVersion)
    {
        check (false, "capture AIFF fixture versions");
        return;
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    const auto reportsDepth = [] (const juce::String& error)
    {
        return error.containsIgnoreCase ("AIFF") && error.contains ("20-bit");
    };
    cratesnip::AudioOpenError failure;
    check (cratesnip::openAudioReader (formats, unsupported.getFile(), nullptr, &failure) == nullptr,
           "20-bit AIFF is rejected before the waveform is opened");
    check (failure.decoders.containsIgnoreCase ("AIFF") && reportsDepth (failure.message),
           "the open error identifies the unsupported AIFF bit depth");

    const cratesnip::FrameRange cut { 2, 7 };
    const auto preview = cratesnip::openVerifiedPreview (formats, unsupported.getFile(), unsupportedVersion, cut, false);
    check (preview.source == nullptr && reportsDepth (preview.error),
           "20-bit AIFF is rejected before preview");
    const auto rejected = cratesnip::exportRegions (unsupported.getFile(), *unsupportedVersion,
                                                     { { cut, "aiff-20-bit.wav", {} } }, folder);
    check (rejected.size() == 1 && reportsDepth (rejected.front().error)
           && rejected.front().file == juce::File() && folder.getNumberOfChildFiles (juce::File::findFiles) == 0,
           "20-bit AIFF export reports its bit depth and publishes no file");
    if (rejected.size() == 1 && rejected.front().file != juce::File())
        rejected.front().file.deleteFile();

    auto reader = cratesnip::openAudioReader (formats, supported.getFile());
    check (reader != nullptr && reader->bitsPerSample == 24 && reader->lengthInSamples == frames,
           "24-bit AIFF still opens normally");
    const auto accepted = cratesnip::exportRegions (supported.getFile(), *supportedVersion,
                                                     { { cut, "aiff-24-bit.wav", {} } }, folder);
    if (accepted.size() != 1 || accepted.front().error.isNotEmpty())
    {
        check (false, "24-bit AIFF still exports");
        return;
    }

    constexpr int cutFrames = 5;
    auto rendered = openWav (accepted.front().file);
    juce::AudioBuffer<float> output (1, cutFrames);
    if (rendered != nullptr && rendered->lengthInSamples == cutFrames
        && rendered->read (output.getArrayOfWritePointers(), 1, 0, cutFrames))
    {
        for (int frame = 0; frame < cutFrames; ++frame)
            check (near (output.getSample (0, frame), static_cast<float> (cut.getStart() + frame - 8) / 32.0f),
                   "24-bit AIFF export preserves the selected samples");
    }
    else
    {
        check (false, "read back exported 24-bit AIFF audio");
    }
    rendered.reset();
    accepted.front().file.deleteFile();
}
} // namespace

int runRegionAudioTests()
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

    testOneShotPreviewTail (check);

    juce::TemporaryFile source (".wav");
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> sink = source.getFile().createOutputStream();
    if (sink == nullptr)
    {
        check (false, "create region test fixture");
        return failures;
    }
    auto writer = wav.createWriterFor (sink, juce::AudioFormatWriterOptions()
                                                .withSampleRate (48000)
                                                .withNumChannels (2)
                                                .withBitsPerSample (24));
    juce::AudioBuffer<float> fixture (2, 12);
    for (int frame = 0; frame < fixture.getNumSamples(); ++frame)
    {
        const auto sample = static_cast<float> (frame + 1) / 16.0f;
        fixture.setSample (0, frame, sample);
        fixture.setSample (1, frame, -sample);
    }
    if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (fixture, 0, fixture.getNumSamples()))
    {
        check (false, "write region test fixture");
        return failures;
    }
    writer.reset();

    const cratesnip::FrameRange region { 2, 7 };
    check (! cratesnip::isSupportedChannelCount (0), "zero channels are rejected");
    check (cratesnip::isSupportedChannelCount (cratesnip::maxSupportedChannels), "the channel limit is inclusive");
    auto oversizedReader = openWav (source.getFile());
    auto oversizedPreviewReader = openWav (source.getFile());
    if (oversizedReader != nullptr && oversizedPreviewReader != nullptr)
    {
        oversizedReader->numChannels = cratesnip::maxSupportedChannels + 1;
        oversizedPreviewReader->numChannels = oversizedReader->numChannels;
        juce::TemporaryFile rejected (".wav");
        const auto result = cratesnip::exportRegion (std::move (oversizedReader), region, rejected.getFile());
        check (result.error == cratesnip::unsupportedChannelCount && ! rejected.getFile().exists(),
               "oversized channel count is rejected before the writer opens");
        check (cratesnip::makePreviewSource (std::move (oversizedPreviewReader), region, false) == nullptr,
               "oversized channel count is rejected before preview");
    }
    else
    {
        check (false, "open channel validation fixtures");
    }

    auto preview = cratesnip::makePreviewSource (openWav (source.getFile()), region, false);
    check (preview != nullptr && preview->getTotalLength() == 5, "preview range length");
    if (preview == nullptr)
        return failures;

    juce::AudioBuffer<float> audition (2, 8);
    preview->getNextAudioBlock ({ &audition, 0, audition.getNumSamples() });

    auto loop = cratesnip::makePreviewSource (openWav (source.getFile()), region, true);
    check (loop != nullptr && loop->isLooping(), "looping preview enabled");
    if (loop != nullptr)
    {
        juce::AudioBuffer<float> repeated (2, 13);
        loop->getNextAudioBlock ({ &repeated, 0, 6 });
        loop->getNextAudioBlock ({ &repeated, 6, 7 });
        for (int channel = 0; channel < repeated.getNumChannels(); ++channel)
            for (int frame = 0; frame < repeated.getNumSamples(); ++frame)
                check (near (fixture.getSample (channel, 2 + frame % 5), repeated.getSample (channel, frame)),
                       "loop wraps at selected frames across audio blocks");
        check (loop->getNextReadPosition() == 3, "loop position remains within the region");
    }

    auto resizedLoop = cratesnip::makePreviewSource (openWav (source.getFile()), { 4, 7 }, true);
    check (resizedLoop != nullptr, "preview accepts adjusted loop bounds");
    if (resizedLoop != nullptr)
    {
        juce::AudioBuffer<float> repeated (2, 7);
        resizedLoop->setNextReadPosition (1);
        resizedLoop->getNextAudioBlock ({ &repeated, 0, repeated.getNumSamples() });
        for (int frame = 0; frame < repeated.getNumSamples(); ++frame)
            check (near (fixture.getSample (0, 4 + (frame + 1) % 3), repeated.getSample (0, frame)),
                   "updated loop repeats only within the new bounds");
    }

    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        const auto unknown = cratesnip::describeAudioOpenFailure (formats, source.getFile().withFileExtension (".WV"));
        check (unknown.decoders.isEmpty() && unknown.message.contains ("no decoder for .wv"),
               "an unsupported extension has a no-decoder explanation");

        const auto aac = cratesnip::describeAudioOpenFailure (formats, source.getFile().withFileExtension (".m4a"));
        check (aac.decoders.contains ("Windows Media Foundation") && aac.message.contains (aac.decoders),
               "a rejected M4A names the Windows AAC reader");

        const auto noExtension = cratesnip::describeAudioOpenFailure (formats, source.getFile().withFileExtension (""));
        check (noExtension.decoders.isEmpty() && noExtension.message.contains ("file extension"),
               "a file without an extension has its own explanation");

        if (auto unusable = openWav (source.getFile()))
        {
            unusable->lengthInSamples = 0;
            const auto error = cratesnip::describeAudioOpenFailure (formats, source.getFile(), unusable.get());
            check (error.decoders == unusable->getFormatName() && error.message.contains ("usable audio stream")
                   && error.message.contains (error.decoders),
                   "a decoder that opened the file can be named when it has no usable audio stream");
        }
        else
        {
            check (false, "open the diagnostic fixture");
        }
    }

    juce::TemporaryFile occupied (".wav");
    check (occupied.getFile().replaceWithText ("existing file"), "write collision fixture");
    const auto exported = cratesnip::exportRegion (openWav (source.getFile()), region, occupied.getFile());
    check (exported.error.isEmpty() && exported.file != occupied.getFile(), "export selects a new filename on collision");
    check (occupied.getFile().loadFileAsString() == "existing file", "export preserves existing file");
    if (exported.error.isNotEmpty())
    {
        std::cout << exported.error << "\n";
        return failures;
    }

    auto readBack = openWav (exported.file);
    check (readBack != nullptr && readBack->lengthInSamples == 5 && readBack->numChannels == 2
           && readBack->sampleRate == 48000 && readBack->bitsPerSample == 24,
           "export keeps source rate and channels with exactly five 24-bit frames");
    juce::AudioBuffer<float> rendered (2, 5);
    if (readBack != nullptr && readBack->read (&rendered, 0, 5, 0, true, true))
    {
        for (int channel = 0; channel < 2; ++channel)
        {
            for (int frame = 0; frame < 5; ++frame)
            {
                const auto expected = fixture.getSample (channel, frame + 2);
                check (near (expected, audition.getSample (channel, frame)), "preview starts and ends at selected frames");
                check (near (expected, rendered.getSample (channel, frame)), "export matches preview frames");
            }
            for (int frame = 5; frame < audition.getNumSamples(); ++frame)
                check (near (0, audition.getSample (channel, frame)), "preview is silent after the selected end");
        }
    }
    else
    {
        check (false, "read back exported frames");
    }
    readBack.reset();
    exported.file.deleteFile();

    juce::TemporaryFile cancelledTarget (".wav");
    const std::atomic_bool cancel { true };
    const auto cancelled = cratesnip::exportRegion (openWav (source.getFile()), region, cancelledTarget.getFile(), &cancel);
    check (cancelled.error.isNotEmpty() && ! cancelledTarget.getFile().exists(),
           "cancelled export leaves no destination file");
    juce::TemporaryFile batchDestination (".batch");
    const auto folder = batchDestination.getFile();
    if (folder.createDirectory().failed())
    {
        check (false, "create batch export folder");
        return failures;
    }

    {
        const auto folderLength = static_cast<int> (std::wcslen (folder.getFullPathName().toWideCharPointer()));
        const auto stemLength = 259 - folderLength - 1 - 4;
        const auto stem = juce::String::repeatedString ("x", stemLength);
        const auto target = folder.getChildFile (stem + ".wav");
        const auto initial = cratesnip::exportRegion (openWav (source.getFile()), region, target);
        check (initial.error.isEmpty() && initial.file == target && target.existsAsFile(),
               "an export path of 259 UTF-16 units still works");
        const auto duplicate = cratesnip::exportRegion (openWav (source.getFile()), region, target);
        check (duplicate.error.startsWith ("The export path is too long.")
               && target.existsAsFile() && folder.getNumberOfChildFiles (juce::File::findFiles) == 1,
               "a collision suffix that exceeds the path limit reports the length error");
        target.deleteFile();

        const auto wideStem = stem.dropLastCharacters (1) + juce::String::charToString (0x1f3b5);
        const auto wideTarget = folder.getChildFile (wideStem + ".wav");
        const auto wideResult = cratesnip::exportRegion (openWav (source.getFile()), region, wideTarget);
        check (wideResult.error.startsWith ("The export path is too long.")
               && folder.getNumberOfChildFiles (juce::File::findFiles) == 0,
               "export path length counts both UTF-16 units of supplementary characters");
        if (wideResult.file == wideTarget)
            wideResult.file.deleteFile();

        const auto deepFolder = folder.getChildFile (juce::String::repeatedString ("d", 249 - folderLength - 1));
        const auto extendedDeepFolder = juce::File::createFileWithoutCheckingPath (R"(\\?\)" + deepFolder.getFullPathName());
        check (extendedDeepFolder.createDirectory().wasOk(), "create a deep export folder");

        // Only the finished WAV fits MAX_PATH. The temporary path and the cleanup wildcard need the prefix.
        const auto deepTarget = deepFolder.getChildFile ("short.wav");
        const auto deepStale = extendedDeepFolder.getChildFile (".cratesnip-" + juce::Uuid().toString() + ".tmp");
        check (deepStale.replaceWithText ("partial"), "create a leftover export with a long path");
        const auto deepVersion = cratesnip::SourceFileAccess (source.getFile()).version();
        const auto deepResults = deepVersion ? cratesnip::exportRegions (source.getFile(), *deepVersion,
                                                                         { { region, "short.wav", {} } }, deepFolder)
                                             : std::vector<cratesnip::ExportResult>();
        check (deepResults.size() == 1 && deepResults.front().error.isEmpty() && deepResults.front().file == deepTarget
               && deepTarget.existsAsFile(), "export a WAV at the path limit using an extended-length temporary path");
        check (! deepStale.exists() && extendedDeepFolder.getNumberOfChildFiles (juce::File::findFiles) == 1,
               "remove stale temporary exports when the cleanup wildcard exceeds MAX_PATH");
        deepTarget.deleteFile();
        deepStale.deleteFile();
        extendedDeepFolder.deleteFile();

        // Unfinished exports left by a power loss are removed. Others' names and open files are kept.
        const auto stale = folder.getChildFile (".cratesnip-" + juce::Uuid().toString() + ".tmp");
        const auto inProgress = folder.getChildFile (".cratesnip-" + juce::Uuid().toString() + ".tmp");
        const auto unrelated = folder.getChildFile (".cratesnip-notes.tmp");
        check (stale.replaceWithText ("partial") && inProgress.replaceWithText ("partial")
               && unrelated.replaceWithText ("keep"), "create leftover export fixtures");
        {
            juce::FileOutputStream held (inProgress); // Opened without delete sharing, like a running export.
            check (held.openedOk() && cratesnip::deleteLeftoverExports (folder) == 1,
                   "delete exactly one leftover temporary export");
        }
        check (! stale.exists() && inProgress.existsAsFile() && unrelated.existsAsFile(),
               "keep open temporary exports and files with other names");
        inProgress.deleteFile();
        unrelated.deleteFile();
    }

   #if JUCE_USE_FLAC
    testTruncatedFlacExport (folder, check);
   #endif

   #if JUCE_USE_MP3AUDIOFORMAT
    testTruncatedMp3Export (folder, check);
   #endif

    testTruncatedAiffExport (folder, check);
    testAiffSampleDepth (folder, check);
    testUnlabeledSurroundExport (check);

    const auto gains = cratesnip::stereoDownmixGains (juce::AudioChannelSet::fromWaveChannelMask (0x3f), 6);
    constexpr float front = 1.0f / (1.0f + 2.0f * 0.70710678f);
    constexpr float surround = front * 0.70710678f;
    const float expected[6][2] { { front, 0 }, { 0, front }, { surround, surround },
                                 { 0, 0 }, { surround, 0 }, { 0, surround } };
    bool correct = gains.size() == 6;
    for (size_t ch = 0; correct && ch < 6; ++ch)
        for (size_t side = 0; side < 2; ++side)
            correct = correct && near (gains[ch][side], expected[ch][side]);
    check (correct, "5.1 preview normalizes each side, centers dialogue and omits LFE");

    const std::vector<cratesnip::Region> cuts {
        { { 0, 3 }, "Artist - Title - 01.wav", "Shared" },
        { { 0, 20 }, "Artist - Title - 02.wav", "Invalid range" },
        { { 7, 12 }, "Artist - Title - 03.wav", "Shared.wav" }
    };
    const auto version = cratesnip::SourceFileAccess (source.getFile()).version();
    check (version.has_value(), "capture the open track version");
    if (! version)
        return failures;

    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const auto verified = cratesnip::openVerifiedPreview (formats, source.getFile(), version, region, false);
        juce::FileOutputStream tagWriter (source.getFile());
        check (verified.source != nullptr && tagWriter.openedOk(),
               "an actual preview lets another program open the file for writing");
    }
    {
        const cratesnip::SourceFileAccess access (source.getFile());
        juce::FileOutputStream tagWriter (source.getFile());
        check (access.version() == version && ! tagWriter.openedOk(), "export access keeps the source unchanged");
    }
    {
        const auto filesBefore = folder.getNumberOfChildFiles (juce::File::findFiles);
        juce::FileOutputStream tagWriter (source.getFile());
        const cratesnip::SourceFileAccess blocked (source.getFile());
        check (tagWriter.openedOk() && ! blocked.version() && blocked.isInUseElsewhere(),
               "a program writing to the source blocks export access");
        const auto locked = cratesnip::exportRegions (source.getFile(), *version, { cuts[0] }, folder);
        check (locked.size() == 1 && locked[0].error == cratesnip::sourceInUse,
               "export says another program is using the source instead of asking to reopen it");
        check (folder.getNumberOfChildFiles (juce::File::findFiles) == filesBefore, "a locked source produces no exports");
    }
    check (! cratesnip::SourceFileAccess (folder.getChildFile ("missing.wav")).isInUseElsewhere()
               && cratesnip::sourceAccessError (cratesnip::SourceFileAccess (folder.getChildFile ("missing.wav")))
                      == cratesnip::sourceUnavailable,
           "a missing source still asks to reopen the track");

    {
        juce::TemporaryFile previewFile (".wav");
        juce::TemporaryFile renamedPreview (".wav");
        juce::TemporaryFile replacementFile (".wav");
        const auto replacement = cratesnip::exportRegion (openWav (source.getFile()), { 0, 1 },
                                                          replacementFile.getFile());
        const auto copied = source.getFile().copyFileTo (previewFile.getFile());
        const auto previewVersion = cratesnip::SourceFileAccess (previewFile.getFile()).version();
        check (replacement.error.isEmpty() && copied && previewVersion.has_value(),
               "prepare original and shorter replacement preview fixtures");
        if (replacement.error.isEmpty() && copied && previewVersion)
        {
            bool replacedDuringOpen = false;
            juce::AudioFormatManager formats;
            formats.registerFormat (new ReplaceOnDecoderOpen ([&]
            {
                replacedDuringOpen = previewFile.getFile().moveFileTo (renamedPreview.getFile())
                                  && replacement.file.moveFileTo (previewFile.getFile());
            }), true);

            const auto original = cratesnip::openVerifiedPreview (formats, previewFile.getFile(),
                                                                  previewVersion, region, false);
            check (replacedDuringOpen, "replace the path after preview validation and before decoder reads");
            check (original.source != nullptr && original.source->getTotalLength() == region.getLength(),
                   "preview decodes the checked handle instead of reopening the replaced path");
            if (original.source != nullptr)
            {
                juce::AudioBuffer<float> originalAudio (2, 5);
                original.source->getNextAudioBlock ({ &originalAudio, 0, 5 });
                check (near (originalAudio.getSample (0, 0), fixture.getSample (0, 2)),
                       "the preview contains audio from the original file");
            }

            const auto stale = cratesnip::openVerifiedPreview (formats, previewFile.getFile(),
                                                               previewVersion, region, false);
            check (stale.source == nullptr && stale.error == cratesnip::sourceUnavailable,
                   "starting another preview detects the replacement");
        }
    }

    const auto batch = cratesnip::exportRegions (source.getFile(), *version, cuts, folder);
    check (batch.size() == 3, "one result for each cut");
    if (batch.size() == 3)
    {
        check (batch[0].error.isEmpty() && batch[1].error.isNotEmpty() && batch[2].error.isEmpty(),
               "a failed range does not prevent exporting the other cuts");
        check (batch[0].file.getParentDirectory() == folder && batch[2].file.getParentDirectory() == folder,
               "batch uses the chosen folder for all files");
        check (batch[0].file.getFileName() == "Shared.wav" && batch[2].file != batch[0].file,
               "duplicate edited filenames stay distinct");
        const auto first = openWav (batch[0].file);
        const auto last = openWav (batch[2].file);
        check (first != nullptr && first->lengthInSamples == 3 && last != nullptr && last->lengthInSamples == 5,
               "non-adjacent cuts keep their independent lengths");
    }
    for (const auto& item : batch)
        if (item.file.getParentDirectory() == folder)
            item.file.deleteFile();

    {
        const std::vector<cratesnip::Region> retryCuts {
            { { 0, 3 }, "First.wav", "First" },
            { { 2, 7 }, "Retry.wav", "Retry" },
            { { 7, 12 }, "Last.wav", "Last" }
        };
        const auto exportCut = [&] (size_t index)
        {
            const auto& cut = retryCuts[index];
            return cratesnip::exportRegion (openWav (source.getFile()), cut.frames,
                                             folder.getChildFile (cratesnip::regionFilename (cut)));
        };

        const auto first = exportCut (0);
        juce::TemporaryFile parkedFolder (".batch");
        const auto parked = folder.moveFileTo (parkedFolder.getFile());
        const auto failed = exportCut (1);
        const auto restored = parked && parkedFolder.getFile().moveFileTo (folder);
        const auto last = exportCut (2);
        const std::vector<cratesnip::ExportResult> results { first, failed, last };
        check (parked && restored && first.error.isEmpty() && failed.error.isNotEmpty() && last.error.isEmpty()
               && folder.getNumberOfChildFiles (juce::File::findFiles, "*.wav") == 2,
               "a temporarily unavailable export folder leaves two completed cuts and one failure");

        const auto pending = cratesnip::failedExportCuts (retryCuts, results);
        check (pending.size() == 1 && pending[0].frames == retryCuts[1].frames && pending[0].name == retryCuts[1].name,
               "retry keeps only the original failed cut and name");

        const auto retried = cratesnip::exportRegions (source.getFile(), *version, pending, folder);
        check (retried.size() == 1 && retried[0].error.isEmpty() && retried[0].file == folder.getChildFile ("Retry.wav")
               && folder.getNumberOfChildFiles (juce::File::findFiles, "*.wav") == 3
               && first.file.existsAsFile() && last.file.existsAsFile(),
               "retry creates exactly one WAV and preserves both completed exports");
        check (cratesnip::failedExportCuts (pending, retried).empty(), "a successful retry clears the failed cuts");

        for (const auto& result : results)
            if (result.file.getParentDirectory() == folder)
                result.file.deleteFile();
        for (const auto& result : retried)
            if (result.file.getParentDirectory() == folder)
                result.file.deleteFile();
    }

    juce::TemporaryFile renamedSource (".wav");
    const auto replaced = source.getFile().moveFileTo (renamedSource.getFile())
                       && renamedSource.getFile().copyFileTo (source.getFile());
    check (replaced, "replace source fixture with an equal-length file");
    if (replaced)
    {
        const auto stale = cratesnip::exportRegions (source.getFile(), *version, cuts, folder);
        check (stale.size() == cuts.size()
               && std::all_of (stale.begin(), stale.end(), [] (const auto& item)
                              { return item.error == cratesnip::sourceUnavailable; }),
               "a replacement source at the same path requires reopening");
        check (folder.getNumberOfChildFiles (juce::File::findFiles) == 0,
               "a replacement source produces no exports");
    }

    folder.deleteFile();

    check (cratesnip::withoutWavExtension ("slice.WAV ") == "slice", "a pasted WAV extension is optional");
    check (cratesnip::withoutWavExtension ("mix.wav.v2") == "mix.wav.v2", "keep dots and internal extension text");
    const cratesnip::Region named { { 1, 2 }, "Artist - Title - 02.wav", "slice" };
    check (cratesnip::regionFilename (named) == "slice.wav", "the editable name exports with a WAV extension");
    const cratesnip::Region fallback { { 1, 2 }, "Artist - Title - 02.wav", " .wav " };
    check (cratesnip::regionFilename (fallback) == fallback.suggestedFilename, "empty edited name uses its suggestion");
    const auto japanese = juce::String::fromUTF8 ("\xe9\x9f\xb3\xe6\xa5\xbd");
    const auto controls = juce::String::fromUTF8 ("\t\r\n\x01\x7f\xc2\x85");
    const auto paste = japanese + controls + "cut.wa\tv";
    check (cratesnip::stripFilenameControls (paste) == japanese + "cut.wav",
           "strip pasted control characters without changing Japanese text");
    const cratesnip::Region pasted { { 1, 2 }, "Artist - Title - 02.wav", paste };
    check (cratesnip::regionFilename (pasted) == japanese + "cut.wav",
           "export strips controls before removing a pasted extension");
    const cratesnip::Region onlyControls { { 1, 2 }, "Artist - Title - 02.wav", controls };
    check (cratesnip::regionFilename (onlyControls) == onlyControls.suggestedFilename,
           "a name containing only controls uses its suggestion");
    const cratesnip::Region reserved { { 1, 2 }, "Artist - Title - 02.wav", "CON.wav" };
    check (cratesnip::regionFilename (reserved) == "_CON.wav", "reserved device name becomes a filename");
    const cratesnip::Region legalSymbols { { 1, 2 }, "Artist - Title - 02.wav", "F#m stab, take@2; ^1" };
    check (cratesnip::regionFilename (legalSymbols) == "F#m stab, take@2; ^1.wav",
           "keep characters that Windows allows in filenames");
    const cratesnip::Region illegalSymbols { { 1, 2 }, "Artist - Title - 02.wav", R"(a<b>c:d"e/f\g|h?i*j)" };
    check (cratesnip::regionFilename (illegalSymbols) == "abcdefghij.wav", "remove characters that Windows forbids");
    const cratesnip::Region longName { { 1, 2 }, "Artist - Title - 02.wav", juce::String::repeatedString ("a", 200) };
    check (cratesnip::regionFilename (longName) == juce::String::repeatedString ("a", 128) + ".wav",
           "long names keep a 128-character stem");

    return failures;
}
