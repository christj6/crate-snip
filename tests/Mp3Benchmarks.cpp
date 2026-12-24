#include "Gapless.h"
#include "Mp3PreviewLoader.h"
#include "RegionExport.h"
#include "RegionPreview.h"
#include "SequentialCut.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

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
        || ! cratesnip::tests::readSequentialCut (*rawReader, { playable.getStart() + start, playable.getStart() + start + longestLoop }, reference))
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
