#pragma once

#include "Region.h"
#include "SourceFile.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <optional>

namespace cratesnip
{

std::unique_ptr<juce::AudioFormatReaderSource> makePreviewSource (std::unique_ptr<juce::AudioFormatReader>,
                                                                  FrameRange, bool looping);

// Reads ahead of playback from construction until destruction. juce::BufferingAudioSource holds its lock
// during file reads, so a slow drive could stall the audio thread and then the message thread. Here only
// the read-ahead thread waits for the file, and the destructor, which waits for a read in progress.
class BufferedPreview final : public juce::PositionableAudioSource, private juce::TimeSliceClient
{
public:
    BufferedPreview (std::unique_ptr<juce::AudioFormatReaderSource>, juce::TimeSliceThread&);
    ~BufferedPreview() override;

    /** Waits until enough audio is buffered to start playing. Returns false if cancelled first. */
    bool waitUntilReady (const std::atomic_bool* cancelled = nullptr);

    void attachTo (juce::AudioTransportSource&);
    double getSampleRate() const { return readerRate; }

    void getNextAudioBlock (const juce::AudioSourceChannelInfo&) override;
    void setNextReadPosition (juce::int64) override;
    juce::int64 getNextReadPosition() const override;
    juce::int64 getTotalLength() const override;
    bool isLooping() const override { return source->isLooping(); }

    // The buffer doesn't depend on the output device, so it stays filled when the device changes.
    void prepareToPlay (int, double) override {}
    void releaseResources() override {}

private:
    int useTimeSlice() override;
    void readChunk (juce::int64 start);

    static constexpr int capacity = 32768, chunkFrames = 2048;

    const std::unique_ptr<juce::AudioFormatReaderSource> source;
    juce::TimeSliceThread& readAhead;
    const double readerRate;
    const bool isMemoryLoop;

    juce::AudioBuffer<float> chunk { 2, chunkFrames }; // Only used by the read-ahead thread.
    juce::WaitableEvent chunkAdded;

    // The buffer holds the frames from position to bufferedEnd, each at its frame number modulo capacity.
    juce::CriticalSection lock;
    juce::AudioBuffer<float> buffer { 2, capacity };
    juce::int64 position = 0, bufferedEnd = 0;
};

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

} // namespace cratesnip
