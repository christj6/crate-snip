#pragma once

#include "ExportController.h"
#include "FoobarRemote.h"
#include "LaunchRequest.h"
#include "PreviewPlayer.h"
#include "WaveformView.h"

namespace cratesnip
{

class EditorComponent final : public juce::Component,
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
    int getNumRows() override;
    juce::String getNameForRow (int) override;
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void selectedRowsChanged (int) override;
    void deleteKeyPressed (int) override;

    void connectPlayer();
    void connectExports();
    struct StartupData;
    void finishLoading (StartupData);
    Region* getRegion (int);
    void addRegion (FrameRange);
    void selectRegion (int);
    void resizeRegion (int, FrameRange);
    void removeRegion();
    void updateSelectionInfo();
    void updateControls();
    void setStatus (const juce::String&);

    LaunchRequest request;
    const juce::File exportSettingsFile;
    juce::AudioFormatManager formats;
    std::vector<Region> regions;
    WaveformView waveform { formats, regions };
    int activeRegion = -1;
    unsigned nextRegionNumber = 1;
    double sourceRate = 0;

    PreviewPlayer player { formats, request.file };

    std::atomic_bool cancelFileJobs { false };
    juce::ThreadPool fileJobs { 1 };
    bool loading = true;
    ExportController exports { *this, request.file, exportSettingsFile, fileJobs, cancelFileJobs };
    std::unique_ptr<juce::AlertWindow> closePrompt;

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
