#pragma once

#include "FoobarRemote.h"
#include "LaunchRequest.h"
#include "Mp3PreviewLoader.h"
#include "WaveformView.h"

namespace cratesnip
{

class EditorComponent final : public juce::Component,
                              private juce::MultiTimer,
                              private juce::ListBoxModel
{
public:
    explicit EditorComponent (LaunchRequest, juce::File settingsFile = {});
    ~EditorComponent() override;

    void startLoading();
    void requestClose (std::function<void()>);

private:
    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void timerCallback (int timerId) override;
    int getNumRows() override;
    juce::String getNameForRow (int) override;
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void selectedRowsChanged (int) override;
    void deleteKeyPressed (int) override;

    struct StartupData;
    void finishLoading (StartupData);
    Region* getRegion (int);
    void addRegion (FrameRange);
    void selectRegion (int);
    void resizeRegion (int, FrameRange);
    void removeRegion();
    void updateSelectionInfo();
    void updateControls();
    void togglePreview();
    void startPreview();
    void applyPreview (FrameRange, VerifiedPreview);
    void finishMp3Preview (FrameRange, bool looping, VerifiedPreview);
    void stopPreview();
    juce::int64 currentPreviewFrame() const;
    void exportAll();
    void chooseFolder();
    void checkExportFolder (const juce::File& folder, std::function<void (bool)> onFinished);
    void pollExportFolder();
    void openFolderChooser (const juce::File& initialFolder, std::vector<Region> cuts = {});
    void showExportFolder (bool available);
    struct ExportBatch
    {
        std::vector<Region> cuts;
        juce::File folder;
    };

    void beginExport (ExportBatch);
    void exportFinished (const ExportBatch&, const std::vector<ExportResult>&);
    void setStatus (const juce::String&);

    LaunchRequest request;
    const juce::File exportSettingsFile;
    juce::AudioFormatManager formats;
    std::vector<Region> regions;
    WaveformView waveform { formats, regions };
    int activeRegion = -1;
    unsigned nextRegionNumber = 1;
    double sourceRate = 0;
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

    std::atomic_bool cancelFileJobs { false };
    juce::ThreadPool fileJobs { 1 };
    bool loading = true;
    std::unique_ptr<juce::FileChooser> chooser;
    bool choosing = false;
    struct FolderCheck;
    std::unique_ptr<FolderCheck> folderCheck;
    bool exporting = false;
    bool useSessionFolder = false;
    juce::File exportFolder;
    std::optional<ExportBatch> retryBatch;
    std::unique_ptr<juce::AlertWindow> closePrompt;
    std::function<void()> closeAfterExport;

    std::unique_ptr<FoobarRemote> foobar;
    juce::Label trackTitle, trackInfo, selectionInfo, folderInfo, status;
    juce::Label regionsTitle, filenameLabel, filenameSuffix;
    juce::ListBox regionList { "Regions" };
    juce::TextEditor filename;
    juce::TextButton remove { "Remove region" };
    juce::TextButton zoomIn { "Zoom in" }, zoomOut { "Zoom out" }, fit { "Fit track" }, playhead { "Playhead" };
    juce::TextButton preview { "Preview" }, exportWav { "Export All" }, folderButton { "Export folder..." };
    juce::TextButton retryFailed { "Retry failed cuts" };
    juce::ToggleButton loopPreview { "Loop preview" };
    juce::TextButton pauseFoobar { "Pause foobar2000" }, resumeFoobar { "Resume foobar2000" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditorComponent)
};

} // namespace cratesnip
