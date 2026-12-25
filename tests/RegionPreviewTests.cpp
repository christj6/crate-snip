#include "RegionAudioTestHelpers.h"
#include "RegionExport.h"
#include "RegionPreview.h"
#include "StereoDownmix.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <array>
#include <iostream>
#include <string>
#include <utility>

namespace region_tests
{
namespace
{
void testOneShotPreviewTail (const Check& check)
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
        preview.waitUntilReady();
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

void testUnlabeledSurroundExport (const Check& check)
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

void testStereoDownmix (const Check& check)
{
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
}

void testLoopBounds (const juce::File& source, const juce::AudioBuffer<float>& fixture,
                     cratesnip::FrameRange region, const Check& check)
{
    auto loop = cratesnip::makePreviewSource (openWav (source), region, true);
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

    auto resizedLoop = cratesnip::makePreviewSource (openWav (source), { 4, 7 }, true);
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
}

void testPreviewMatchesExport (const juce::File& source, const juce::AudioBuffer<float>& fixture,
                               cratesnip::FrameRange region, const Check& check)
{
    auto preview = cratesnip::makePreviewSource (openWav (source), region, false);
    check (preview != nullptr && preview->getTotalLength() == 5, "preview range length");
    if (preview == nullptr)
        return;

    juce::AudioBuffer<float> audition (2, 8);
    preview->getNextAudioBlock ({ &audition, 0, audition.getNumSamples() });

    juce::TemporaryFile occupied (".wav");
    check (occupied.getFile().replaceWithText ("existing file"), "write collision fixture");
    const auto exported = cratesnip::exportRegion (openWav (source), region, occupied.getFile());
    check (exported.error.isEmpty() && exported.file != occupied.getFile(), "export selects a new filename on collision");
    check (occupied.getFile().loadFileAsString() == "existing file", "export preserves existing file");
    if (exported.error.isNotEmpty())
    {
        std::cout << exported.error << "\n";
        return;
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
}
} // namespace

void testRegionPreview (const juce::File& source, const juce::AudioBuffer<float>& fixture,
                        cratesnip::FrameRange region, const Check& check)
{
    testOneShotPreviewTail (check);
    testLoopBounds (source, fixture, region, check);
    testPreviewMatchesExport (source, fixture, region, check);
    testUnlabeledSurroundExport (check);
    testStereoDownmix (check);
}
} // namespace region_tests
