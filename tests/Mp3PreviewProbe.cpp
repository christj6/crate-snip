#include "Gapless.h"
#include "Mp3Frames.h"
#include "RegionAudio.h"
#include "RegionExport.h"
#include "RegionPreview.h"
#include "SequentialCut.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <utility>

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
    if (! cratesnip::tests::readSequentialCut (*raw, referenceRange, reference) || reference.getMagnitude (0, reference.getNumSamples()) < 0.05f)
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
            const auto msSince = [] (auto before) { return std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - before).count(); };
            auto prepareMs = msSince (preparing);
            if (preview.source == nullptr || preview.source->getTotalLength() != mode.frames || preview.source->isLooping() != mode.looping)
            {
                errors.add ("Could not prepare the marked preview. " + preview.error);
            }
            else
            {
                cratesnip::BufferedPreview buffered (std::move (preview.source), readAhead);
                buffered.waitUntilReady();
                prepareMs = msSince (preparing);
                juce::AudioTransportSource transport;
                transport.prepareToPlay (blockSize, rate);
                const auto attaching = std::chrono::steady_clock::now();
                buffered.attachTo (transport);
                attachMs = msSince (attaching);
                transport.start();

                // Render across loop wraps and beyond the one-shot end. Use normal-sized device blocks.
                const auto audioFrames = mode.looping ? mode.frames * 2 : mode.frames;
                const auto renderFrames = ((audioFrames + blockSize - 1) / blockSize + 1) * blockSize;
                juce::AudioBuffer<float> playback (channels, renderFrames);
                for (int frame = 0; frame < renderFrames; frame += blockSize)
                {
                    buffered.waitUntilReady(); // This loop renders faster than playback, so let the reader keep up.
                    transport.getNextAudioBlock ({ &playback, frame, blockSize });
                }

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
