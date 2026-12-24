#pragma once

#include "ExportController.h"
#include "FoobarRemote.h"
#include "LaunchRequest.h"
#include "PreviewPlayer.h"
#include "RegionPanel.h"
#include "WaveformView.h"

namespace cratesnip
{

class EditorComponent final : public juce::Component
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

    void connectRegions();
    void connectPlayer();
    void connectExports();
    struct StartupData;
    void finishLoading (StartupData);
    void updateSelectionInfo();
    void updateControls();
    void setStatus (const juce::String&);

    LaunchRequest request;
    const juce::File exportSettingsFile;
    juce::AudioFormatManager formats;
    RegionPanel regionPanel;
    WaveformView waveform { formats, regionPanel.getRegions() };
    unsigned nextRegionNumber = 1;
    double sourceRate = 0;

    std::atomic_bool cancelFileJobs { false };
    juce::ThreadPool fileJobs { 1 };
    bool loading = true;
    std::unique_ptr<juce::AlertWindow> closePrompt;

    std::unique_ptr<FoobarRemote> foobar;
    juce::Label trackTitle, trackInfo, selectionInfo, folderInfo, status;
    juce::TextButton zoomIn { "Zoom in" }, zoomOut { "Zoom out" }, fit { "Fit track" }, playhead { "Playhead" };
    juce::TextButton preview { "Preview" }, exportWav { "Export All" }, folderButton { "Export folder..." };
    juce::TextButton retryFailed { "Retry failed cuts" };
    juce::ToggleButton loopPreview { "Loop preview" };
    juce::TextButton pauseFoobar { "Pause foobar2000" }, resumeFoobar { "Resume foobar2000" };

    PreviewPlayer player { formats, request.file };
    ExportController exports { *this, request.file, exportSettingsFile, fileJobs, cancelFileJobs };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditorComponent)
};

} // namespace cratesnip
