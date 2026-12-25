#pragma once

#include "PreviewLoader.h"

#include <juce_audio_devices/juce_audio_devices.h>

namespace cratesnip
{

// Plays the active region on the default output, and follows its bounds while looping.
// Everything runs on the message thread. Set every callback before use.
class PreviewPlayer final : private juce::Timer
{
public:
    explicit PreviewPlayer (juce::File source);
    ~PreviewPlayer() override;

    std::function<void (std::optional<juce::int64>)> onFrameChanged;
    std::function<void()> onStateChanged;
    std::function<void (const juce::String&)> onError;

    void setSourceVersion (const std::optional<SourceVersion>& version) { sourceVersion = version; }

    /** True while a preview plays or one is being prepared. */
    bool isActive() const { return previewSource != nullptr || loader.isPending(); }

    void toggle (std::optional<FrameRange> selection);
    void stop();

    /** Restarts an active preview after the loop setting changes. */
    void setLooping (bool);

    /** Call after the active region's bounds change, so the preview uses the new ones. */
    void regionResized (FrameRange);

private:
    void timerCallback() override;
    void start();
    void apply (FrameRange, ReadyPreview);
    juce::int64 currentFrame() const;

    const juce::File source;
    std::optional<SourceVersion> sourceVersion;

    juce::AudioDeviceManager deviceManager;
    juce::TimeSliceThread readAhead { "CrateSnip preview" };
    std::unique_ptr<BufferedPreview, DeleteOnWorker> previewSource;
    juce::AudioTransportSource transport;
    juce::AudioSourcePlayer player;
    bool looping = false;
    FrameRange requestedRange, previewRange;
    double previewStartedAtMs = 0;
    PreviewLoader loader { readAhead, [this] (FrameRange frames, ReadyPreview ready)
    {
        apply (frames, std::move (ready));
    } };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PreviewPlayer)
};

} // namespace cratesnip
