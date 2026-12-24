#include "PreviewPlayer.h"

#include <cmath>

namespace cratesnip
{

PreviewPlayer::PreviewPlayer (juce::AudioFormatManager& formatManager, juce::File sourceFile)
    : formats (formatManager), source (std::move (sourceFile))
{
}

PreviewPlayer::~PreviewPlayer()
{
    cancelUpdates();
    closeOutput();
}

void PreviewPlayer::cancelUpdates()
{
    stopTimer();
    mp3Preview.cancel();
}

void PreviewPlayer::closeOutput()
{
    deviceManager.removeAudioCallback (&player);
    player.setSource (nullptr);
    transport.setSource (nullptr);
    previewSource.reset();
    readAhead.stopThread (-1);
}

void PreviewPlayer::toggle()
{
    if (isActive())
        stop();
    else
        start();
}

void PreviewPlayer::loopingChanged()
{
    if (transport.isPlaying() || mp3Preview.isPending())
        start();
}

void PreviewPlayer::regionResized (FrameRange range)
{
    if (mp3Preview.isPending() && sourceVersion)
        mp3Preview.request (source, *sourceVersion, range, isLooping());
}

void PreviewPlayer::start()
{
    const auto active = getRegion();
    if (! active)
        return;

    const auto bounds = *active;
    const auto looping = isLooping();
    if (sourceVersion && source.hasFileExtension ("mp3"))
    {
        mp3Preview.request (source, *sourceVersion, bounds, looping);
        onStateChanged();
        return;
    }

    mp3Preview.cancel();
    apply (bounds, openVerifiedPreview (formats, source, sourceVersion, bounds, looping));
}

void PreviewPlayer::finishMp3Preview (FrameRange bounds, bool looping, VerifiedPreview prepared)
{
    const auto active = getRegion();
    if (! active)
        return;

    if (*active == bounds && isLooping() == looping)
        apply (bounds, std::move (prepared));
    else
        start();
}

void PreviewPlayer::apply (FrameRange bounds, VerifiedPreview prepared)
{
    if (prepared.source == nullptr)
    {
        stop();
        onError (prepared.error);
        return;
    }

    if (deviceManager.getCurrentAudioDevice() == nullptr)
    {
        // Opens the current default output each time, so a preview follows a changed default device.
        const auto error = deviceManager.initialiseWithDefaultDevices (0, 2);
        if (error.isNotEmpty() || deviceManager.getCurrentAudioDevice() == nullptr)
        {
            stop();
            onError ((error.isNotEmpty() ? error : juce::String ("No audio output device is available."))
                       + " If foobar2000 uses exclusive (WASAPI) output, stop its playback and try again.");
            return;
        }

        player.setSource (&transport);
        deviceManager.addAudioCallback (&player);
    }

    if (! readAhead.isThreadRunning() && ! readAhead.startThread())
    {
        stop();
        onError ("Could not start the preview reader.");
        return;
    }

    const auto resumeFrame = previewSource != nullptr ? currentFrame() : bounds.getStart();
    // Wait for the audio thread to fade out the playing source first. setSource() alone leaves the
    // transport rendering one more block from the new source while setPosition() moves it below.
    transport.stop();
    auto buffered = std::make_unique<BufferedPreview> (std::move (prepared.source), readAhead);
    const auto readerRate = buffered->getSampleRate();
    buffered->attachTo (transport);
    previewSource = std::move (buffered);
    previewRange = bounds;

    const auto startFrame = bounds.contains (resumeFrame) ? resumeFrame : bounds.getStart();
    if (startFrame > bounds.getStart())
        transport.setPosition (static_cast<double> (startFrame - bounds.getStart()) / readerRate);

    transport.start();
    previewStartedAtMs = juce::Time::getMillisecondCounterHiRes();
    onFrameChanged (startFrame);
    startTimer (1000 / 30);
    onStateChanged();
}

void PreviewPlayer::stop()
{
    mp3Preview.cancel();
    stopTimer();
    if (previewSource != nullptr)
    {
        transport.stop();
        transport.setSource (nullptr);
        previewSource.reset();
    }

    // Release the output between previews. A shared-mode stream left open blocks foobar2000's
    // exclusive (WASAPI) output from resuming on the same device.
    if (deviceManager.getCurrentAudioDevice() != nullptr)
        deviceManager.closeAudioDevice();
    onFrameChanged (std::nullopt);
    onStateChanged();
}

void PreviewPlayer::timerCallback()
{
    if (mp3Preview.isPending())
    {
        if (previewSource != nullptr && transport.isPlaying())
            onFrameChanged (currentFrame());
        return;
    }

    if (! transport.isPlaying() || deviceManager.getCurrentAudioDevice() == nullptr)
    {
        stop();
        return;
    }

    // Mouse drags can update the region faster than the buffered source can be rebuilt.
    constexpr auto rangeUpdateIntervalMs = 120.0;
    const auto active = getRegion();
    if (isLooping() && active && *active != previewRange
        && juce::Time::getMillisecondCounterHiRes() - previewStartedAtMs >= rangeUpdateIntervalMs)
    {
        start();
        return;
    }

    onFrameChanged (currentFrame());
}

juce::int64 PreviewPlayer::currentFrame() const
{
    const auto rate = previewSource->getSampleRate();
    const auto elapsed = static_cast<juce::int64> (std::llround (transport.getCurrentPosition() * rate));
    return juce::jlimit (previewRange.getStart(), previewRange.getEnd() - 1, previewRange.getStart() + elapsed);
}

} // namespace cratesnip
