#include "RegionAudioTestHelpers.h"
#include "RegionAudio.h"
#include "RegionExport.h"
#include "RegionPreview.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace region_tests
{
namespace
{
#if JUCE_USE_FLAC
void testTruncatedFlacExport (const juce::File& folder, const Check& check)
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

void testTruncatedAiffExport (const juce::File& folder, const Check& check)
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
void testTruncatedMp3Export (const juce::File& folder, const Check& check)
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

void testAiffSampleDepth (const juce::File& folder, const Check& check)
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

void testDamagedAudio (const juce::File& folder, const Check& check)
{
   #if JUCE_USE_FLAC
    testTruncatedFlacExport (folder, check);
   #endif

   #if JUCE_USE_MP3AUDIOFORMAT
    testTruncatedMp3Export (folder, check);
   #endif

    testTruncatedAiffExport (folder, check);
    testAiffSampleDepth (folder, check);
}
} // namespace region_tests
