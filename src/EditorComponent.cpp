#include "EditorComponent.h"

#include <cmath>
#include <system_error>
#include <thread>

namespace cratesnip
{
namespace
{

constexpr int previewTimer = 1;
constexpr int folderCheckTimer = 2;

juce::PropertiesFile::Options exportSettingsOptions()
{
    static juce::InterProcessLock lock ("CrateSnip.ExportFolder");
    juce::PropertiesFile::Options options;
    options.applicationName = "CrateSnip";
    options.filenameSuffix = "settings";
    options.millisecondsBeforeSaving = -1;
    options.processLock = &lock;
    return options;
}

juce::PropertiesFile openExportSettings (const juce::File& settingsFile)
{
    const auto options = exportSettingsOptions();
    return juce::PropertiesFile (settingsFile == juce::File() ? options.getDefaultFile() : settingsFile, options);
}

juce::File loadExportFolder (const juce::File& settingsFile)
{
    const auto settings = openExportSettings (settingsFile);
    const auto path = settings.getValue ("exportFolder");
    return juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File();
}

bool saveExportFolder (const juce::File& settingsFile, const juce::File& folder)
{
    auto settings = openExportSettings (settingsFile);
    settings.setValue ("exportFolder", folder.getFullPathName());
    return settings.saveIfNeeded();
}

class WavFilenameFilter final : public juce::TextEditor::InputFilter
{
public:
    juce::String filterNewText (juce::TextEditor& editor, const juce::String& text) override
    {
        const auto cleaned = stripFilenameControls (text);
        // Only remove a pasted extension at the end of the name.
        return editor.getHighlightedRegion().getEnd() == editor.getTotalNumChars()
                 ? withoutWavExtension (cleaned) : cleaned;
    }
};

juce::String rangeText (FrameRange range, double sampleRate)
{
    return formatTime (static_cast<double> (range.getStart()) / sampleRate)
           + " to " + formatTime (static_cast<double> (range.getEnd()) / sampleRate);
}

} // namespace

struct EditorComponent::StartupData
{
    void openTrack (const juce::File&, const std::atomic_bool* cancelled);

    std::optional<SourceVersion> version;
    std::unique_ptr<juce::AudioFormatReader> reader;
    juce::String error;
    juce::File exportFolder;
    std::unique_ptr<FoobarRemote> foobar;
};

struct EditorComponent::FolderCheck
{
    enum class Result { pending, available, unavailable };

    std::shared_ptr<std::atomic<Result>> result = std::make_shared<std::atomic<Result>> (Result::pending);
    std::function<void (bool)> onFinished;
    double startedAtMs = juce::Time::getMillisecondCounterHiRes();
    std::optional<juce::String> previousStatus;
};

EditorComponent::EditorComponent (LaunchRequest launchRequest, juce::File settingsFile)
    : request (std::move (launchRequest)), exportSettingsFile (std::move (settingsFile))
{
    juce::Component* const components[] { &waveform, &trackTitle, &trackInfo, &selectionInfo, &folderInfo,
                                          &status, &zoomIn, &zoomOut, &fit, &playhead, &preview,
                                          &loopPreview, &exportWav, &folderButton, &retryFailed, &pauseFoobar, &resumeFoobar,
                                          &regionsTitle, &regionList, &filenameLabel, &filename, &filenameSuffix,
                                          &remove };
    for (auto* component : components)
        addAndMakeVisible (component);

    trackTitle.setFont (juce::FontOptions (26.0f, juce::Font::bold));
    trackInfo.setColour (juce::Label::textColourId, juce::Colour (0xffa6b2c1));
    status.setColour (juce::Label::textColourId, juce::Colour (0xffbac4cf));
    folderInfo.setColour (juce::Label::textColourId, juce::Colour (0xffa6b2c1));
    regionsTitle.setText ("Regions", juce::dontSendNotification);
    regionsTitle.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    filenameLabel.setText ("WAV filename", juce::dontSendNotification);
    filename.setTitle ("WAV filename");
    filename.setSelectAllWhenFocused (true);
    filename.setInputFilter (new WavFilenameFilter(), true);
    filenameSuffix.setText (wavExtension, juce::dontSendNotification);
    filenameSuffix.setJustificationType (juce::Justification::centred);
    filenameSuffix.setColour (juce::Label::backgroundColourId, juce::Colour (0xff2c3744));
    filenameSuffix.setColour (juce::Label::textColourId, juce::Colour (0xffafbfce));
    filenameSuffix.setInterceptsMouseClicks (false, false);
    filenameSuffix.setAccessible (false);
    regionList.setTitle ("Regions");
    regionList.setModel (this);
    regionList.setRowHeight (49);
    regionList.setColour (juce::ListBox::backgroundColourId, juce::Colour (0xff161c24));
    filename.onTextChange = [this]
    {
        if (auto* active = getRegion (activeRegion))
        {
            active->name = filename.getText();
            regionList.repaintRow (activeRegion);
        }
    };
    filename.onFocusLost = [this]
    {
        const auto* active = getRegion (activeRegion);
        const auto text = filename.getText();
        const auto stem = withoutWavExtension (text);
        if (active != nullptr && active->name == text && stem != text)
            filename.setText (stem, false);
    };
    filename.onReturnKey = filename.onFocusLost;
    remove.onClick = [this] { removeRegion(); };

    zoomIn.onClick = [this] { waveform.zoom (0.5); };
    zoomOut.onClick = [this] { waveform.zoom (2.0); };
    fit.onClick = [this] { waveform.fitTrack(); };
    playhead.onClick = [this] { waveform.showPlayhead(); };
    preview.onClick = [this] { togglePreview(); };
    loopPreview.onClick = [this]
    {
        if (transport.isPlaying() || mp3Preview.isPending())
            startPreview();
    };
    exportWav.onClick = [this] { exportAll(); };
    retryFailed.onClick = [this]
    {
        if (retryBatch)
            beginExport (*retryBatch);
    };
    folderButton.onClick = [this] { chooseFolder(); };
    waveform.onRegionCreated = [this] (FrameRange range) { addRegion (range); };
    waveform.onRegionSelected = [this] (int index) { selectRegion (index); };
    waveform.onRegionResized = [this] (int index, FrameRange range) { resizeRegion (index, range); };
    pauseFoobar.onClick = [this]
    {
        const auto error = foobar->pause();
        setStatus (error.isEmpty() ? juce::String ("Pause sent to foobar2000.") : error);
        updateControls();
    };
    resumeFoobar.onClick = [this]
    {
        stopPreview();
        const auto error = foobar->resume();
        setStatus (error.isEmpty() ? juce::String ("Play sent to foobar2000.") : error);
        updateControls();
    };

    trackTitle.setText (request.title.isNotEmpty() ? request.title : request.file.getFileNameWithoutExtension(),
                        juce::dontSendNotification);
    formats.registerBasicFormats();
    waveform.setLoading (true);
    selectRegion (-1);
    setSize (1040, 620);
}

EditorComponent::~EditorComponent()
{
    stopTimer (folderCheckTimer);
    folderCheck.reset();
    stopTimer (previewTimer);

    regionList.setModel (nullptr);
    chooser.reset();
    mp3Preview.cancel();
    cancelFileJobs.store (true);
    fileJobs.removeAllJobs (true, -1);

    deviceManager.removeAudioCallback (&player);
    player.setSource (nullptr);
    transport.setSource (nullptr);
    previewSource.reset();
    readAhead.stopThread (-1);
}

void EditorComponent::requestClose (std::function<void()> close)
{
    if (closePrompt != nullptr || closeAfterExport)
        return;

    if (! exporting && regions.empty())
    {
        close();
        return;
    }

    const auto message = exporting
        ? "Closing now will cancel any unfinished exports and discard the region markers."
        : "Closing this window will discard the region markers.";
    closePrompt = std::make_unique<juce::AlertWindow> ("Close CrateSnip?", message,
                                                      juce::MessageBoxIconType::WarningIcon, this);
    closePrompt->addButton (exporting ? "Cancel export and close" : "Discard markers and close", 1);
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

            if (! safe->exporting)
            {
                close();
                return;
            }

            // Let the worker finish cancelling before quitting, without blocking the message thread.
            safe->closeAfterExport = std::move (close);
            safe->cancelFileJobs.store (true);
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
    exportFolder = std::move (data.exportFolder);
    foobar = std::move (data.foobar);
    showExportFolder (true);
    checkExportFolder (exportFolder, [this] (bool available) { showExportFolder (available); });

    if (data.reader == nullptr)
    {
        waveform.setOpenError (std::move (data.error));
        updateControls();
        return;
    }

    sourceVersion = data.version;
    const auto& reader = data.reader;
    sourceRate = reader->sampleRate;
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

int EditorComponent::getNumRows()
{
    return static_cast<int> (regions.size());
}

Region* EditorComponent::getRegion (int index)
{
    return index >= 0 && index < getNumRows() ? &regions[static_cast<size_t> (index)] : nullptr;
}

juce::String EditorComponent::getNameForRow (int row)
{
    if (const auto* region = getRegion (row))
        return regionFilename (*region);
    return {};
}

void EditorComponent::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    const auto* region = getRegion (row);
    if (region == nullptr)
        return;

    g.fillAll (juce::Colour (selected ? 0xff274867 : 0xff161c24));
    g.setColour (juce::Colour (0xfff0f4f7));
    g.setFont (14.0f);
    g.drawText (regionFilename (*region), 10, 5, width - 20, 20, juce::Justification::centredLeft);
    g.setColour (juce::Colour (0xffafbfce));
    g.setFont (12.0f);
    g.drawText (rangeText (region->frames, sourceRate), 10, 25, width - 20, 18, juce::Justification::centredLeft);
    g.setColour (juce::Colour (0xff2c3744));
    g.fillRect (0, height - 1, width, 1);
}

void EditorComponent::selectedRowsChanged (int row)
{
    selectRegion (row);
    waveform.revealRegion (row);
}

void EditorComponent::deleteKeyPressed (int row)
{
    if (row == activeRegion)
        removeRegion();
}

void EditorComponent::addRegion (FrameRange range)
{
    const auto name = request.suggestedFilename (nextRegionNumber++);
    regions.push_back ({ range, name, name });
    regionList.updateContent();
    selectRegion (getNumRows() - 1);
}

void EditorComponent::selectRegion (int index)
{
    const auto* region = getRegion (index);
    const auto selected = region != nullptr ? index : -1;
    if (activeRegion != selected)
    {
        stopPreview();
        // setText keeps the previous undo history when two cuts have the same name.
        filename.clear();
    }
    activeRegion = selected;

    juce::SparseSet<int> rows;
    if (region != nullptr)
        rows.addRange ({ selected, selected + 1 });
    regionList.setSelectedRows (rows, juce::dontSendNotification);
    if (region != nullptr)
        regionList.scrollToEnsureRowIsOnscreen (selected);

    waveform.setActiveRegion (selected);
    filename.setText (region != nullptr ? withoutWavExtension (region->name) : juce::String(), false);
    updateSelectionInfo();
    updateControls();
}

void EditorComponent::resizeRegion (int index, FrameRange range)
{
    if (auto* region = getRegion (index); region != nullptr && region->frames != range)
    {
        if (index == activeRegion && ! loopPreview.getToggleState())
            stopPreview();
        region->frames = range;
        if (index == activeRegion && mp3Preview.isPending() && sourceVersion)
            mp3Preview.request (request.file, *sourceVersion, range, loopPreview.getToggleState());
        waveform.repaint();
        regionList.repaintRow (index);
        updateSelectionInfo();
    }
}

void EditorComponent::removeRegion()
{
    if (getRegion (activeRegion) == nullptr)
        return;

    stopPreview();
    // Deleting this cut can put the next cut at the same selected row.
    filename.clear();
    const auto removedIndex = activeRegion;
    regions.erase (regions.begin() + removedIndex);
    regionList.updateContent();
    selectRegion (juce::jmin (removedIndex, getNumRows() - 1));
}

void EditorComponent::updateSelectionInfo()
{
    juce::String description;
    if (const auto* active = getRegion (activeRegion))
    {
        const auto range = active->frames;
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
    const auto hasSelection = getRegion (activeRegion) != nullptr;
    zoomIn.setEnabled (waveform.hasTrack());
    zoomOut.setEnabled (waveform.hasTrack());
    fit.setEnabled (waveform.hasTrack());
    playhead.setEnabled (waveform.hasPlayhead());
    preview.setEnabled (hasSelection);
    loopPreview.setEnabled (waveform.hasTrack());
    preview.setButtonText (previewSource != nullptr || mp3Preview.isPending() ? "Stop preview" : "Preview");
    filename.setEnabled (hasSelection);
    filenameSuffix.setEnabled (hasSelection);
    remove.setEnabled (hasSelection);
    folderButton.setEnabled (! loading && ! choosing && ! exporting);
    exportWav.setEnabled (! regions.empty() && ! choosing && ! exporting);
    retryFailed.setVisible (retryBatch.has_value());
    retryFailed.setEnabled (retryBatch.has_value() && ! choosing && ! exporting);
    if (retryBatch)
        retryFailed.setTooltip ("Retry with the original filenames in " + retryBatch->folder.getFullPathName());
    const auto hasFoobar = foobar != nullptr && foobar->isAvailable();
    pauseFoobar.setEnabled (hasFoobar);
    resumeFoobar.setEnabled (hasFoobar);
    const auto playbackTooltip = hasFoobar ? "" : "Open the track with Cut samples… in foobar2000 to control playback.";
    pauseFoobar.setTooltip (playbackTooltip);
    resumeFoobar.setTooltip (playbackTooltip);
}

void EditorComponent::togglePreview()
{
    if (previewSource != nullptr || mp3Preview.isPending())
        stopPreview();
    else
        startPreview();
}

void EditorComponent::startPreview()
{
    const auto* active = getRegion (activeRegion);
    if (active == nullptr)
        return;

    const auto bounds = active->frames;
    const auto looping = loopPreview.getToggleState();
    if (sourceVersion && request.file.hasFileExtension ("mp3"))
    {
        mp3Preview.request (request.file, *sourceVersion, bounds, looping);
        updateControls();
        return;
    }

    mp3Preview.cancel();
    applyPreview (bounds, openVerifiedPreview (formats, request.file, sourceVersion, bounds, looping));
}

void EditorComponent::finishMp3Preview (FrameRange bounds, bool looping, VerifiedPreview prepared)
{
    const auto* active = getRegion (activeRegion);
    if (active == nullptr)
        return;

    if (active->frames == bounds && loopPreview.getToggleState() == looping)
        applyPreview (bounds, std::move (prepared));
    else
        startPreview();
}

void EditorComponent::applyPreview (FrameRange bounds, VerifiedPreview prepared)
{
    if (prepared.source == nullptr)
    {
        stopPreview();
        setStatus (prepared.error);
        return;
    }

    if (deviceManager.getCurrentAudioDevice() == nullptr)
    {
        // Opens the current default output each time, so a preview follows a changed default device.
        const auto error = deviceManager.initialiseWithDefaultDevices (0, 2);
        if (error.isNotEmpty() || deviceManager.getCurrentAudioDevice() == nullptr)
        {
            stopPreview();
            setStatus ((error.isNotEmpty() ? error : juce::String ("No audio output device is available."))
                       + " If foobar2000 uses exclusive (WASAPI) output, stop its playback and try again.");
            return;
        }

        player.setSource (&transport);
        deviceManager.addAudioCallback (&player);
    }

    if (! readAhead.isThreadRunning() && ! readAhead.startThread())
    {
        stopPreview();
        setStatus ("Could not start the preview reader.");
        return;
    }

    const auto currentFrame = previewSource != nullptr ? currentPreviewFrame() : bounds.getStart();
    // Wait for the audio thread to fade out the playing source first. setSource() alone leaves the
    // transport rendering one more block from the new source while setPosition() moves it below.
    transport.stop();
    auto buffered = std::make_unique<BufferedPreview> (std::move (prepared.source), readAhead);
    const auto readerRate = buffered->getSampleRate();
    buffered->attachTo (transport);
    previewSource = std::move (buffered);
    previewRange = bounds;

    const auto startFrame = bounds.contains (currentFrame) ? currentFrame : bounds.getStart();
    if (startFrame > bounds.getStart())
        transport.setPosition (static_cast<double> (startFrame - bounds.getStart()) / readerRate);

    transport.start();
    previewStartedAtMs = juce::Time::getMillisecondCounterHiRes();
    waveform.setPreviewFrame (startFrame);
    startTimer (previewTimer, 1000 / 30);
    updateControls();
}

void EditorComponent::stopPreview()
{
    mp3Preview.cancel();
    stopTimer (previewTimer);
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
    waveform.setPreviewFrame (std::nullopt);
    updateControls();
}

void EditorComponent::timerCallback (int timerId)
{
    if (timerId == folderCheckTimer)
    {
        pollExportFolder();
        return;
    }

    if (mp3Preview.isPending())
    {
        if (previewSource != nullptr && transport.isPlaying())
            waveform.setPreviewFrame (currentPreviewFrame());
        return;
    }

    if (! transport.isPlaying() || deviceManager.getCurrentAudioDevice() == nullptr)
    {
        stopPreview();
        return;
    }

    // Mouse drags can update the region faster than the buffered source can be rebuilt.
    constexpr auto rangeUpdateIntervalMs = 120.0;
    const auto* active = getRegion (activeRegion);
    if (loopPreview.getToggleState() && active != nullptr && active->frames != previewRange
        && juce::Time::getMillisecondCounterHiRes() - previewStartedAtMs >= rangeUpdateIntervalMs)
    {
        startPreview();
        return;
    }

    waveform.setPreviewFrame (currentPreviewFrame());
}

juce::int64 EditorComponent::currentPreviewFrame() const
{
    const auto rate = previewSource->getSampleRate();
    const auto elapsed = static_cast<juce::int64> (std::llround (transport.getCurrentPosition() * rate));
    return juce::jlimit (previewRange.getStart(), previewRange.getEnd() - 1, previewRange.getStart() + elapsed);
}

void EditorComponent::showExportFolder (bool available)
{
    juce::String description = "No export folder selected";
    if (exportFolder != juce::File())
    {
        description = "Export folder  " + exportFolder.getFullPathName();
        if (! available)
            description += " (unavailable)";
        else if (useSessionFolder)
            description += " (this window)";
    }
    folderInfo.setText (description, juce::dontSendNotification);
    folderInfo.setTooltip (description);
}

void EditorComponent::exportAll()
{
    if (regions.empty() || choosing || exporting)
        return;

    const auto folder = exportFolder;
    checkExportFolder (folder, [this, folder, cuts = regions] (bool available) mutable
    {
        showExportFolder (available);
        if (available)
            beginExport ({ std::move (cuts), folder });
        else
            openFolderChooser (request.file.getParentDirectory(), std::move (cuts));
    });
}

void EditorComponent::chooseFolder()
{
    if (choosing || exporting)
        return;

    const auto folder = exportFolder;
    checkExportFolder (folder, [this, folder] (bool available)
    {
        showExportFolder (available);
        openFolderChooser (available ? folder : request.file.getParentDirectory());
    });
}

void EditorComponent::checkExportFolder (const juce::File& folder, std::function<void (bool)> onFinished)
{
    if (folder == juce::File())
    {
        onFinished (false);
        return;
    }

    auto check = std::make_unique<FolderCheck>();
    check->onFinished = std::move (onFinished);
    try
    {
        // The worker owns only the path and result. It can finish after the editor and
        // JUCE's message queue have been destroyed.
        std::thread ([folder, result = check->result]
        {
            result->store (folder.isDirectory() ? FolderCheck::Result::available : FolderCheck::Result::unavailable);
        }).detach();
    }
    catch (const std::system_error&)
    {
        setStatus ("Could not start the export folder check. Try again.");
        updateControls();
        return;
    }

    folderCheck = std::move (check);
    choosing = true;
    updateControls();
    startTimer (folderCheckTimer, 20);
}

void EditorComponent::pollExportFolder()
{
    if (closePrompt != nullptr)
        return;

    static constexpr auto checkingMessage = "Checking the export folder...";
    const auto result = folderCheck->result->load();
    if (result == FolderCheck::Result::pending)
    {
        if (! folderCheck->previousStatus && juce::Time::getMillisecondCounterHiRes() - folderCheck->startedAtMs >= 300.0)
        {
            folderCheck->previousStatus = status.getText();
            setStatus (checkingMessage);
        }
        return;
    }

    stopTimer (folderCheckTimer);
    auto completed = std::move (folderCheck);
    choosing = false;
    if (completed->previousStatus && status.getText() == checkingMessage)
        setStatus (*completed->previousStatus);
    updateControls();
    completed->onFinished (result == FolderCheck::Result::available);
}

void EditorComponent::openFolderChooser (const juce::File& initialFolder, std::vector<Region> cuts)
{
    if (choosing || exporting)
        return;

    chooser = std::make_unique<juce::FileChooser> ("Choose export folder", initialFolder, "*", false, false, this);
    choosing = true;
    updateControls();

    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer<EditorComponent> (this), cuts = std::move (cuts)]
                          (const auto& dialog) mutable
                          {
                              if (safe == nullptr)
                                  return;

                              safe->choosing = false;
                              const auto folder = dialog.getResult();
                              if (folder == juce::File())
                              {
                                  safe->updateControls();
                                  return;
                              }

                              safe->checkExportFolder (folder, [safe, folder, cuts = std::move (cuts)] (bool available) mutable
                              {
                                  if (! available)
                                  {
                                      safe->setStatus ("The selected export folder is unavailable.");
                                      return;
                                  }

                                  safe->exportFolder = folder;
                                  safe->useSessionFolder = ! saveExportFolder (safe->exportSettingsFile, folder);
                                  safe->showExportFolder (true);
                                  safe->setStatus ({});
                                  if (! cuts.empty())
                                      safe->beginExport ({ std::move (cuts), folder });
                              });
                          });
}

void EditorComponent::beginExport (ExportBatch batch)
{
    if (batch.cuts.empty() || ! sourceVersion || choosing || exporting)
        return;

    retryBatch.reset();
    exporting = true;
    updateControls();
    const auto count = batch.cuts.size();
    setStatus ("Exporting " + juce::String (count) + (count == 1 ? " region..." : " regions..."));
    fileJobs.addJob ([safe = juce::Component::SafePointer<EditorComponent> (this), source = request.file,
                      version = *sourceVersion, batch = std::move (batch), cancelled = &cancelFileJobs]() mutable
    {
        auto results = exportRegions (source, version, batch.cuts, batch.folder, cancelled);
        juce::MessageManager::callAsync ([safe, batch = std::move (batch), results = std::move (results)]
        {
            if (safe != nullptr)
                safe->exportFinished (batch, results);
        });
    });
}

void EditorComponent::exportFinished (const ExportBatch& batch, const std::vector<ExportResult>& results)
{
    exporting = false;
    if (closeAfterExport)
    {
        auto close = std::move (closeAfterExport);
        close();
        return;
    }

    const auto& cuts = batch.cuts;
    auto failed = failedExportCuts (cuts, results);
    if (! failed.empty())
        retryBatch = ExportBatch { std::move (failed), batch.folder };

    int saved = 0;
    juce::StringArray errors;
    for (size_t i = 0; i < results.size(); ++i)
    {
        if (results[i].error.isEmpty())
            ++saved;
        else
            errors.add (regionFilename (cuts[i]) + " - " + results[i].error);
    }

    const auto summary = "Exported " + juce::String (saved) + " of " + juce::String (cuts.size()) + " WAV files.";
    setStatus (summary);
    updateControls();
    if (! errors.isEmpty())
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                               "Some regions could not be exported",
                                               summary + "\n\n" + errors.joinIntoString ("\n")
                                               + "\n\nRetry failed cuts uses the original filenames and folder. "
                                                 "Use it after fixing a temporary problem, such as reconnecting the drive."
                                                 "\n\nTo use a different filename or folder, make the change and click Export All. "
                                                 "Exporting to the same folder again can create numbered copies.");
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
    exportWav.setBounds (actions.removeFromLeft (116));
    actions.removeFromLeft (8);
    folderButton.setBounds (actions.removeFromLeft (116));
    actions.removeFromLeft (8);
    retryFailed.setBounds (actions.removeFromLeft (156));
    area.removeFromBottom (10);

    auto side = area.removeFromRight (260);
    area.removeFromRight (14);
    regionsTitle.setBounds (side.removeFromTop (26));
    auto nameControls = side.removeFromBottom (91);
    filenameLabel.setBounds (nameControls.removeFromTop (23));
    auto filenameRow = nameControls.removeFromTop (29);
    filenameSuffix.setBounds (filenameRow.removeFromRight (44));
    filename.setBounds (filenameRow);
    nameControls.removeFromTop (7);
    remove.setBounds (nameControls.removeFromLeft (116));
    regionList.setBounds (side);

    selectionInfo.setBounds (area.removeFromBottom (28));
    waveform.setBounds (area);
}

bool EditorComponent::keyPressed (const juce::KeyPress& key)
{
    if (key.getKeyCode() == juce::KeyPress::spaceKey && preview.isEnabled())
    {
        togglePreview();
        return true;
    }
    return false;
}

} // namespace cratesnip
