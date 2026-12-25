#include "PreviewLoader.h"
#include "RegionAudioTestHelpers.h"

#include <iostream>
#include <optional>

namespace
{
using region_tests::Check;

constexpr int rate = 48000;

/** Stands in for a file on a drive that stops responding once playback has started. */
struct StalledFile
{
    // One buffering chunk past the frames that waitUntilReady needs.
    static constexpr juce::int64 firstStalledFrame = 14336;

    juce::WaitableEvent reading { true }, resume { true };
    std::atomic_bool timedOut { false };
};

class StalledReader final : public juce::AudioFormatReader
{
public:
    explicit StalledReader (StalledFile& stalledFile) : AudioFormatReader (nullptr, "Stalled file"), file (stalledFile)
    {
        sampleRate = rate;
        numChannels = 2;
        lengthInSamples = rate;
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples (int* const* dest, int channels, int offset, juce::int64 start, int count) override
    {
        if (start >= StalledFile::firstStalledFrame)
        {
            file.reading.signal();
            if (! file.resume.wait (5000))
                file.timedOut.store (true);
        }
        for (int channel = 0; channel < channels; ++channel)
            if (dest[channel] != nullptr)
                juce::FloatVectorOperations::fill (reinterpret_cast<float*> (dest[channel]) + offset, 0.5f, count);
        return true;
    }

private:
    StalledFile& file;
};

// The calls below come from the audio and message threads. None may wait for the read in progress.
void testStalledFile (const Check& check)
{
    StalledFile file;
    juce::TimeSliceThread readAhead ("Stalled preview test");
    juce::ThreadPool worker { 1 };
    if (! readAhead.startThread())
    {
        check (false, "start the stalled preview reader thread");
        return;
    }

    auto source = std::make_unique<juce::AudioFormatReaderSource> (new StalledReader (file), true);
    std::unique_ptr<cratesnip::BufferedPreview, cratesnip::DeleteOnWorker> preview {
        new cratesnip::BufferedPreview (std::move (source), readAhead), cratesnip::DeleteOnWorker { &worker } };
    const std::atomic_bool cancelled { true };
    check (! preview->waitUntilReady (&cancelled), "a cancelled preview stops waiting for its file");
    check (preview->waitUntilReady(), "a preview is ready before its whole buffer is filled");
    check (file.reading.wait (5000), "the reader thread reaches the stalled part of the file");

    juce::AudioTransportSource transport;
    constexpr int blockSize = 512;
    transport.prepareToPlay (blockSize, rate);
    preview->attachTo (transport);
    transport.start();

    juce::AudioBuffer<float> output (2, blockSize);
    const auto render = [&]
    {
        output.clear();
        transport.getNextAudioBlock ({ &output, 0, blockSize });
        return output.getMagnitude (0, blockSize) > 0.4f;
    };
    bool playedBuffer = true;
    for (juce::int64 frame = 0; frame < StalledFile::firstStalledFrame; frame += blockSize)
        playedBuffer = playedBuffer && render();
    check (playedBuffer, "a stalled preview plays the audio it has buffered");

    const auto stalledAt = preview->getNextReadPosition();
    check (! render() && transport.isPlaying() && preview->getNextReadPosition() == stalledAt,
           "a stalled preview pauses in silence without skipping any frames");

    transport.setSource (nullptr);
    preview.reset();
    check (! file.timedOut.load(), "playing and closing a preview never wait for a stalled read");
    file.resume.signal();
    worker.removeAllJobs (false, -1);
}

/** Fails one read after writing part of it, as a decoder can when its file becomes unreadable. */
class FailingReader final : public juce::AudioFormatReader
{
public:
    static constexpr juce::int64 firstFailedFrame = 4096;

    FailingReader() : AudioFormatReader (nullptr, "Failing file")
    {
        sampleRate = rate;
        numChannels = 2;
        lengthInSamples = rate;
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples (int* const* dest, int channels, int offset, juce::int64 start, int count) override
    {
        const auto fails = ! failed && start >= firstFailedFrame;
        failed = failed || fails;
        if (fails)
            failedFrames = { start, start + count };
        for (int channel = 0; channel < channels; ++channel)
            if (dest[channel] != nullptr)
                juce::FloatVectorOperations::fill (reinterpret_cast<float*> (dest[channel]) + offset, 0.5f, fails ? count / 2 : count);
        return ! fails;
    }

    cratesnip::FrameRange failedFrames; // Read this once the preview is ready.

private:
    bool failed = false;
};

void testFailedRead (const Check& check)
{
    juce::TimeSliceThread readAhead ("Failed read test");
    if (! readAhead.startThread())
    {
        check (false, "start the failed read thread");
        return;
    }

    auto reader = std::make_unique<FailingReader>();
    const auto& failing = *reader;
    cratesnip::BufferedPreview preview (std::make_unique<juce::AudioFormatReaderSource> (reader.release(), true), readAhead);
    preview.waitUntilReady();

    juce::AudioBuffer<float> output (2, 12000);
    preview.getNextAudioBlock (juce::AudioSourceChannelInfo (output));
    const auto failed = failing.failedFrames;
    bool matches = ! failed.isEmpty() && failed.getEnd() < output.getNumSamples();
    for (int channel = 0; channel < output.getNumChannels(); ++channel)
        for (int frame = 0; frame < output.getNumSamples(); ++frame)
            matches = matches && region_tests::near (output.getSample (channel, frame), failed.contains (frame) ? 0.0f : 0.5f);
    check (matches, "a failed read plays as silence and the audio after it stays in place");
}

class DispatchDeadline final : private juce::Timer
{
public:
    DispatchDeadline() { startTimer (5000); }

private:
    void timerCallback() override
    {
        stopTimer();
        juce::MessageManager::getInstance()->stopDispatchLoop();
    }
};

void testLoader (const juce::File& track, const Check& check)
{
    juce::TimeSliceThread readAhead ("Preview loader test");
    const auto version = cratesnip::SourceFileAccess (track).version();
    if (! version || ! readAhead.startThread())
    {
        check (false, "prepare the preview loader test");
        return;
    }

    auto replaced = *version;
    ++replaced.bytes;
    const cratesnip::FrameRange latest { 2, 9 };
    int deliveries = 0;
    std::optional<cratesnip::PreviewLoader> loader;
    loader.emplace (readAhead, [&] (cratesnip::FrameRange frames, cratesnip::ReadyPreview ready)
    {
        if (++deliveries == 1)
        {
            check (frames == latest && ready.preview != nullptr && ready.preview->isLooping()
                   && ready.preview->getTotalLength() == latest.getLength() && ! loader->isPending(),
                   "only the latest WAV preview is delivered");
            loader->request (track, replaced, latest, false);
            return;
        }

        check (ready.preview == nullptr && ready.error == cratesnip::sourceUnavailable,
               "a preview of a replaced file reports an error");
        juce::MessageManager::getInstance()->stopDispatchLoop();
    });

    loader->request (track, version, { 0, 4 }, true);
    loader->cancel();
    check (! loader->isPending(), "cancelling leaves no pending preview");
    loader->request (track, version, { 1, 5 }, true);
    loader->request (track, version, latest, true);
    check (loader->isPending() && deliveries == 0, "a WAV preview is opened in the background");

    const DispatchDeadline deadline;
    juce::MessageManager::getInstance()->runDispatchLoop();
    check (deliveries == 2, "the loader delivers each preview that wasn't cancelled or replaced");
}

} // namespace

int runPreviewLoaderTests()
{
    const juce::ScopedJuceInitialiser_GUI gui;
    int failures = 0;
    const Check check = [&] (bool ok, const char* description)
    {
        if (! ok)
        {
            ++failures;
            std::cout << "FAIL: " << description << '\n';
        }
    };

    testStalledFile (check);
    testFailedRead (check);

    const juce::TemporaryFile track (".wav");
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = track.getFile().createOutputStream();
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                   .withSampleRate (rate)
                                                   .withNumChannels (2)
                                                   .withBitsPerSample (24));
    juce::AudioBuffer<float> samples (2, 16);
    samples.clear();
    const auto written = writer != nullptr && writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples());
    writer.reset();
    check (written, "write the preview loader fixture");
    if (written)
        testLoader (track.getFile(), check);
    return failures;
}
