#include "EditorComponent.h"

#include <cmath>

namespace cratesnip
{
namespace
{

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
    preview.onClick = [this] { player.toggle(); };
    loopPreview.onClick = [this] { player.loopingChanged(); };
    exportWav.onClick = [this] { exports.exportAll (regions); };
    retryFailed.onClick = [this] { exports.retryFailed(); };
    folderButton.onClick = [this] { exports.chooseFolder(); };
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
        player.stop();
        const auto error = foobar->resume();
        setStatus (error.isEmpty() ? juce::String ("Play sent to foobar2000.") : error);
        updateControls();
    };

    connectPlayer();
    connectExports();

    trackTitle.setText (request.title.isNotEmpty() ? request.title : request.file.getFileNameWithoutExtension(),
                        juce::dontSendNotification);
    formats.registerBasicFormats();
    waveform.setLoading (true);
    selectRegion (-1);
    setSize (1040, 620);
}

EditorComponent::~EditorComponent()
{
    exports.cancelFolderSelection();
    player.cancelUpdates();
    regionList.setModel (nullptr);
    cancelFileJobs.store (true);
    fileJobs.removeAllJobs (true, -1);
    player.closeOutput();
}

void EditorComponent::connectPlayer()
{
    player.getRegion = [this]() -> std::optional<FrameRange>
    {
        if (const auto* active = getRegion (activeRegion))
            return active->frames;
        return {};
    };
    player.isLooping = [this] { return loopPreview.getToggleState(); };
    player.onFrameChanged = [this] (std::optional<juce::int64> frame) { waveform.setPreviewFrame (frame); };
    player.onStateChanged = [this] { updateControls(); };
    player.onError = [this] (const juce::String& message) { setStatus (message); };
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

    if (! exports.isExporting() && regions.empty())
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
        waveform.setOpenError (std::move (data.error));
        updateControls();
        return;
    }

    player.setSourceVersion (data.version);
    exports.setSourceVersion (data.version);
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
        player.stop();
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
            player.stop();
        region->frames = range;
        if (index == activeRegion)
            player.regionResized (range);
        waveform.repaint();
        regionList.repaintRow (index);
        updateSelectionInfo();
    }
}

void EditorComponent::removeRegion()
{
    if (getRegion (activeRegion) == nullptr)
        return;

    player.stop();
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
    preview.setButtonText (player.isActive() ? "Stop preview" : "Preview");
    filename.setEnabled (hasSelection);
    filenameSuffix.setEnabled (hasSelection);
    remove.setEnabled (hasSelection);
    folderButton.setEnabled (! loading && ! exports.isChoosing() && ! exports.isExporting());
    exportWav.setEnabled (! regions.empty() && ! exports.isChoosing() && ! exports.isExporting());
    const auto retryFolder = exports.getRetryFolder();
    retryFailed.setVisible (retryFolder.has_value());
    retryFailed.setEnabled (retryFolder.has_value() && ! exports.isChoosing() && ! exports.isExporting());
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
        player.toggle();
        return true;
    }
    return false;
}

} // namespace cratesnip
