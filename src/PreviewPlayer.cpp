#include "PreviewPlayer.h"

#include <cmath>

namespace cratesnip
{

PreviewPlayer::PreviewPlayer (juce::File sourceFile) : source (std::move (sourceFile))
{
}

PreviewPlayer::~PreviewPlayer()
{
    stopTimer();
    loader.cancel();
    deviceManager.removeAudioCallback (&player);
    player.setSource (nullptr);
    transport.setSource (nullptr);
    previewSource.reset();
    readAhead.stopThread (-1);
}

void PreviewPlayer::toggle (std::optional<FrameRange> selection)
{
    if (isActive())
        stop();
    else if (selection)
    {
        requestedRange = *selection;
        start();
    }
}

void PreviewPlayer::setLooping (bool shouldLoop)
{
    looping = shouldLoop;
    if (transport.isPlaying() || loader.isPending())
        start();
}

void PreviewPlayer::regionResized (FrameRange range)
{
    if (! isActive())
        return;

    requestedRange = range;
    if (! looping)
        stop();
    // The timer follows the new bounds during playback. Replacing the pending request on every mouse
    // move could keep the loop from updating until the drag ends.
    else if (loader.isPending() && previewSource == nullptr)
        start();
}

void PreviewPlayer::start()
{
    if (! readAhead.isThreadRunning() && ! readAhead.startThread())
    {
        stop();
        onError ("Could not start the preview reader.");
        return;
    }

    // The loader delivers only the latest request and drops cancelled results.
    loader.request (source, sourceVersion, requestedRange, looping);
    onStateChanged();
}

void PreviewPlayer::apply (FrameRange bounds, ReadyPreview ready)
{
    if (ready.preview == nullptr)
    {
        // The region changed while this was being opened, so the error may no longer apply.
        if (bounds != requestedRange)
        {
            start();
            return;
        }

        stop();
        onError (ready.error);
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

    const auto resumeFrame = previewSource != nullptr ? currentFrame() : bounds.getStart();
    // Wait for the audio thread to fade out the playing source first. setSource() alone leaves the
    // transport rendering one more block from the new source while setPosition() moves it below.
    transport.stop();
    const auto readerRate = ready.preview->getSampleRate();
    ready.preview->attachTo (transport);
    previewSource = std::move (ready.preview);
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
    loader.cancel();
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
    if (loader.isPending())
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
    if (looping && requestedRange != previewRange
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
