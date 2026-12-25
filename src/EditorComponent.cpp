#include "EditorComponent.h"
#include "ErrorLog.h"
#include "RegionAudio.h"

#include <cmath>

namespace cratesnip
{

struct EditorComponent::StartupData
{
    void openTrack (const juce::File&, const std::atomic_bool* cancelled);

    std::optional<SourceVersion> version;
    std::unique_ptr<juce::AudioFormatReader> reader;
    juce::String error;
    juce::File exportFolder;
    std::unique_ptr<FoobarRemote> foobar;
};

EditorComponent::EditorComponent (LaunchRequest launchRequest, juce::File settingsFile)
    : request (std::move (launchRequest)), exportSettingsFile (std::move (settingsFile))
{
    juce::Component* const components[] { &waveform, &trackTitle, &trackInfo, &selectionInfo, &folderInfo,
                                          &status, &zoomIn, &zoomOut, &fit, &playhead, &preview,
                                          &loopPreview, &exportAll, &folderButton, &retryFailed, &pauseFoobar, &resumeFoobar,
                                          &regionPanel };
    for (auto* component : components)
        addAndMakeVisible (component);

    trackTitle.setFont (juce::FontOptions (26.0f, juce::Font::bold));
    trackInfo.setColour (juce::Label::textColourId, juce::Colour (0xffa6b2c1));
    status.setColour (juce::Label::textColourId, juce::Colour (0xffbac4cf));
    folderInfo.setColour (juce::Label::textColourId, juce::Colour (0xffa6b2c1));

    zoomIn.onClick = [this] { waveform.zoom (0.5); };
    zoomOut.onClick = [this] { waveform.zoom (2.0); };
    fit.onClick = [this] { waveform.fitTrack(); };
    playhead.onClick = [this] { waveform.showPlayhead(); };
    preview.onClick = [this] { player.toggle (regionPanel.selectedFrames()); };
    loopPreview.onClick = [this] { player.setLooping (loopPreview.getToggleState()); };
    exportAll.onClick = [this] { exports.exportAll (regionPanel.getRegions()); };
    retryFailed.onClick = [this] { exports.retryFailed(); };
    folderButton.onClick = [this] { exports.chooseFolder(); };
    pauseFoobar.onClick = [this]
    {
        const auto error = foobar->pause();
        setStatus (error.isEmpty() ? juce::String ("Pause sent to foobar2000.") : error);
        updateControls();
    };
    resumeFoobar.onClick = [this]
    {
        player.stop();
        const auto error = foobar->resume();
        setStatus (error.isEmpty() ? juce::String ("Play sent to foobar2000.") : error);
        updateControls();
    };

    connectRegions();
    connectPlayer();
    connectExports();

    trackTitle.setText (request.title.isNotEmpty() ? request.title : request.file.getFileNameWithoutExtension(),
                        juce::dontSendNotification);
    formats.registerBasicFormats();
    waveform.setLoading (true);
    updateControls();
    setSize (1040, 620);
}

EditorComponent::~EditorComponent()
{
    cancelFileJobs.store (true);
    fileJobs.removeAllJobs (true, -1);
}

void EditorComponent::connectRegions()
{
    waveform.onRegionCreated = [this] (FrameRange range)
    {
        regionPanel.addRegion (range, request.suggestedFilename (nextRegionNumber++));
    };
    waveform.onRegionSelected = [this] (int index) { regionPanel.selectRegion (index); };
    waveform.onRegionResized = [this] (int index, FrameRange range)
    {
        regionPanel.resizeRegion (index, range);
        waveform.repaint();
    };
    regionPanel.onSelectionChanged = [this] (int index)
    {
        if (player.isActive())
            player.stop();
        waveform.setActiveRegion (index);
        updateSelectionInfo();
        updateControls();
    };
    regionPanel.onSelectionResized = [this] (FrameRange range)
    {
        player.regionResized (range);
        updateSelectionInfo();
    };
    regionPanel.onRevealRegion = [this] (int index) { waveform.revealRegion (index); };
}

void EditorComponent::connectPlayer()
{
    player.onFrameChanged = [this] (std::optional<juce::int64> frame) { waveform.setPreviewFrame (frame); };
    player.onStateChanged = [this] { updateControls(); };
    player.onError = [this] (const juce::String& message)
    {
        logError ("Preview", request.file, message);
        setStatus (message);
    };
}

void EditorComponent::connectExports()
{
    exports.onStateChanged = [this] { updateControls(); };
    exports.onFolderChanged = [this] (const juce::String& description)
    {
        folderInfo.setText (description, juce::dontSendNotification);
        folderInfo.setTooltip (description);
    };
    exports.onStatus = [this] (const juce::String& message) { setStatus (message); };
    exports.getStatus = [this] { return status.getText(); };
    exports.isClosePromptOpen = [this] { return closePrompt != nullptr; };
}

void EditorComponent::requestClose (std::function<void()> close)
{
    if (closePrompt != nullptr || exports.isClosing())
        return;

    if (! exports.isExporting() && regionPanel.getRegions().empty())
    {
        close();
        return;
    }

    const auto message = exports.isExporting()
        ? "Closing now will cancel any unfinished exports and discard the region markers."
        : "Closing this window will discard the region markers.";
    closePrompt = std::make_unique<juce::AlertWindow> ("Close CrateSnip?", message,
                                                      juce::MessageBoxIconType::WarningIcon, this);
    closePrompt->addButton (exports.isExporting() ? "Cancel export and close" : "Discard markers and close", 1);
    closePrompt->addButton ("Keep editing", 0, juce::KeyPress (juce::KeyPress::escapeKey),
                            juce::KeyPress (juce::KeyPress::returnKey));
    closePrompt->enterModalState (true, juce::ModalCallbackFunction::create (
        [safe = juce::Component::SafePointer<EditorComponent> (this), close = std::move (close)] (int result) mutable
        {
            if (safe == nullptr)
                return;

            safe->closePrompt.reset();
            if (result != 1)
                return;

            if (! safe->exports.isExporting())
            {
                close();
                return;
            }

            // Let the worker finish cancelling before quitting, without blocking the message thread.
            safe->exports.cancelThenClose (std::move (close));
            safe->setStatus ("Cancelling export before closing...");
            safe->setEnabled (false);
        }));
    closePrompt->getButton ("Keep editing")->grabKeyboardFocus();
}

void EditorComponent::startLoading()
{
    fileJobs.addJob ([safe = juce::Component::SafePointer<EditorComponent> (this),
                      file = request.file, foobarTarget = request.foobarTarget,
                      settingsFile = exportSettingsFile, cancelled = &cancelFileJobs]
    {
        StartupData data;
        data.openTrack (file, cancelled);
        if (cancelled->load())
            return;

        data.exportFolder = loadExportFolder (settingsFile);
        if (cancelled->load())
            return;

        data.foobar = std::make_unique<FoobarRemote> (foobarTarget);
        juce::MessageManager::callAsync ([safe, data = std::move (data)] () mutable
        {
            if (safe != nullptr)
                safe->finishLoading (std::move (data));
        });
    });
}

void EditorComponent::StartupData::openTrack (const juce::File& file, const std::atomic_bool* cancelled)
{
    if (! file.existsAsFile())
    {
        error = file == juce::File() ? "Open a track from foobar2000." : "File not found.";
        return;
    }

    const SourceFileAccess access (file);
    version = access.version();
    if (! version)
    {
        error = sourceAccessError (access);
        return;
    }

    juce::AudioFormatManager trackFormats;
    trackFormats.registerBasicFormats();
    AudioOpenError failure;
    auto opened = openAudioReader (trackFormats, file, cancelled, &failure);
    if (opened == nullptr || opened->lengthInSamples <= 0 || opened->sampleRate <= 0
        || ! std::isfinite (opened->sampleRate))
    {
        error = failure.message.isNotEmpty() ? std::move (failure.message)
                                             : describeAudioOpenFailure (trackFormats, file, opened.get()).message;
        return;
    }

    if (! isSupportedChannelCount (opened->numChannels))
    {
        error = unsupportedChannelCount;
        return;
    }

    reader = std::move (opened);
}

void EditorComponent::finishLoading (StartupData data)
{
    loading = false;
    foobar = std::move (data.foobar);
    exports.setInitialFolder (std::move (data.exportFolder));

    if (data.reader == nullptr)
    {
        if (request.file != juce::File())
            logError ("Open", request.file, data.error);
        waveform.setOpenError (std::move (data.error));
        updateControls();
        return;
    }

    player.setSourceVersion (data.version);
    exports.setSourceVersion (data.version);
    const auto& reader = data.reader;
    sourceRate = reader->sampleRate;
    regionPanel.setSampleRate (sourceRate);
    juce::String info;
    if (request.artist.isNotEmpty())
        info << request.artist << "  |  ";
    info << reader->getFormatName() << "  |  " << sourceRate << " Hz  |  "
         << static_cast<int> (reader->numChannels) << " ch  |  "
         << formatTime (static_cast<double> (reader->lengthInSamples) / sourceRate);
    trackInfo.setText (info, juce::dontSendNotification);
    waveform.setTrack (std::move (data.reader), request.positionSeconds);
    updateSelectionInfo();
    updateControls();
    if (! request.problems.isEmpty())
        setStatus (request.problems[0]);
}

void EditorComponent::updateSelectionInfo()
{
    juce::String description;
    if (const auto selected = regionPanel.selectedFrames())
    {
        const auto range = *selected;
        description << rangeText (range, sourceRate) << "  |  "
                    << formatTime (static_cast<double> (range.getLength()) / sourceRate)
                    << "  |  " << range.getLength() << " frames";
    }
    else if (waveform.hasTrack())
    {
        description = "Drag across the waveform to add a region.";
    }
    selectionInfo.setText (description, juce::dontSendNotification);
}

void EditorComponent::updateControls()
{
    zoomIn.setEnabled (waveform.hasTrack());
    zoomOut.setEnabled (waveform.hasTrack());
    fit.setEnabled (waveform.hasTrack());
    playhead.setEnabled (waveform.hasPlayhead());
    preview.setEnabled (regionPanel.selectedFrames().has_value());
    loopPreview.setEnabled (waveform.hasTrack());
    preview.setButtonText (player.isActive() ? "Stop preview" : "Preview");
    const auto exportsIdle = ! exports.isBusy();
    folderButton.setEnabled (! loading && exportsIdle);
    exportAll.setEnabled (! regionPanel.getRegions().empty() && exportsIdle);
    const auto retryFolder = exports.getRetryFolder();
    retryFailed.setVisible (retryFolder.has_value());
    retryFailed.setEnabled (retryFolder.has_value() && exportsIdle);
    if (retryFolder)
        retryFailed.setTooltip ("Retry with the original filenames in " + retryFolder->getFullPathName());
    const auto hasFoobar = foobar != nullptr && foobar->isAvailable();
    pauseFoobar.setEnabled (hasFoobar);
    resumeFoobar.setEnabled (hasFoobar);
    const auto playbackTooltip = hasFoobar ? "" : "Open the track with Cut samples… in foobar2000 to control playback.";
    pauseFoobar.setTooltip (playbackTooltip);
    resumeFoobar.setTooltip (playbackTooltip);
}

void EditorComponent::setStatus (const juce::String& message)
{
    status.setText (message, juce::dontSendNotification);
    status.setTooltip (message);
}

void EditorComponent::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff202831));
}

void EditorComponent::resized()
{
    auto area = getLocalBounds().reduced (16);
    trackTitle.setBounds (area.removeFromTop (34));
    trackInfo.setBounds (area.removeFromTop (24));
    area.removeFromTop (12);

    auto tools = area.removeFromTop (32);
    for (auto* button : { &zoomIn, &zoomOut, &fit, &playhead })
    {
        button->setBounds (tools.removeFromLeft (90));
        tools.removeFromLeft (8);
    }
    area.removeFromTop (10);

    status.setBounds (area.removeFromBottom (24));
    auto footer = area.removeFromBottom (28);
    resumeFoobar.setBounds (footer.removeFromRight (130));
    footer.removeFromRight (8);
    pauseFoobar.setBounds (footer.removeFromRight (130));
    footer.removeFromRight (8);
    folderInfo.setBounds (footer);
    area.removeFromBottom (4);

    auto actions = area.removeFromBottom (36);
    preview.setBounds (actions.removeFromLeft (116));
    actions.removeFromLeft (8);
    loopPreview.setBounds (actions.removeFromLeft (132));
    actions.removeFromLeft (8);
    exportAll.setBounds (actions.removeFromLeft (116));
    actions.removeFromLeft (8);
    folderButton.setBounds (actions.removeFromLeft (116));
    actions.removeFromLeft (8);
    retryFailed.setBounds (actions.removeFromLeft (156));
    area.removeFromBottom (10);

    regionPanel.setBounds (area.removeFromRight (260));
    area.removeFromRight (14);
    selectionInfo.setBounds (area.removeFromBottom (28));
    waveform.setBounds (area);
}

bool EditorComponent::keyPressed (const juce::KeyPress& key)
{
    if (key.getKeyCode() == juce::KeyPress::spaceKey && preview.isEnabled())
    {
        player.toggle (regionPanel.selectedFrames());
        return true;
    }
    return false;
}

} // namespace cratesnip
