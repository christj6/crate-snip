#pragma once

#include "Mp3PreviewLoader.h"
#include "RegionPreview.h"

#include <juce_audio_devices/juce_audio_devices.h>

namespace cratesnip
{

// Plays the active region on the default output, and follows its bounds while looping.
// Everything runs on the message thread. Set every callback before use.
class PreviewPlayer final : private juce::Timer
{
public:
    PreviewPlayer (juce::AudioFormatManager&, juce::File source);
    ~PreviewPlayer() override;

    /** The active region's current bounds, or nothing when no region is active. */
    std::function<std::optional<FrameRange>()> getRegion;
    std::function<bool()> isLooping;
    std::function<void (std::optional<juce::int64>)> onFrameChanged;
    std::function<void()> onStateChanged;
    std::function<void (const juce::String&)> onError;

    void setSourceVersion (const std::optional<SourceVersion>& version) { sourceVersion = version; }

    /** True while a preview plays or an MP3 preview is being prepared. */
    bool isActive() const { return previewSource != nullptr || mp3Preview.isPending(); }

    void toggle();
    void stop();

    /** Restarts an active preview after the loop setting changes. */
    void loopingChanged();

    /** Call after the active region's bounds change, so an MP3 preview being prepared uses the new ones. */
    void regionResized (FrameRange);

    /** Stops updates and pending MP3 work without waiting. Audio plays until closeOutput. */
    void cancelUpdates();
    void closeOutput();

private:
    void timerCallback() override;
    void start();
    void apply (FrameRange, VerifiedPreview);
    void finishMp3Preview (FrameRange, bool looping, VerifiedPreview);
    juce::int64 currentFrame() const;

    juce::AudioFormatManager& formats;
    const juce::File source;
    std::optional<SourceVersion> sourceVersion;

    juce::AudioDeviceManager deviceManager;
    juce::TimeSliceThread readAhead { "CrateSnip preview" };
    std::unique_ptr<BufferedPreview> previewSource;
    juce::AudioTransportSource transport;
    juce::AudioSourcePlayer player;
    FrameRange previewRange;
    double previewStartedAtMs = 0;
    Mp3PreviewLoader mp3Preview { [this] (FrameRange frames, bool looping, VerifiedPreview prepared)
    {
        finishMp3Preview (frames, looping, std::move (prepared));
    } };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PreviewPlayer)
};

} // namespace cratesnip
