#pragma once

#include "RegionExport.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <optional>

namespace cratesnip
{

/** The export folder saved for new windows. An empty settings file uses CrateSnip's own. */
juce::File loadExportFolder (const juce::File& settingsFile);

// Chooses and checks the export folder, runs exports on the shared worker and keeps failed cuts for a retry.
// Everything else runs on the message thread. Set every callback before use.
class ExportController final : private juce::Timer
{
public:
    /** The owner is the component that file dialogs open over. */
    ExportController (juce::Component& owner, juce::File source, juce::File settingsFile,
                      juce::ThreadPool& fileJobs, std::atomic_bool& cancelFileJobs);
    ~ExportController() override;

    std::function<void()> onStateChanged;
    std::function<void (const juce::String& description)> onFolderChanged;
    std::function<void (const juce::String&)> onStatus;
    std::function<juce::String()> getStatus;

    /** Folder check results wait while the close prompt is open. */
    std::function<bool()> isClosePromptOpen;

    void setSourceVersion (const std::optional<SourceVersion>& version) { sourceVersion = version; }

    /** Shows the saved folder, then checks that it's available. */
    void setInitialFolder (juce::File);

    void exportAll (const std::vector<Region>&);
    void retryFailed();
    void chooseFolder();

    /** Cancels a running export, and calls back once the worker has stopped. */
    void cancelThenClose (std::function<void()> close);

    /** Drops the folder check and any open dialog. */
    void cancelFolderSelection();

    bool isChoosing() const { return choosing; }
    bool isExporting() const { return exporting; }
    bool isClosing() const { return closeAfterExport != nullptr; }

    /** Where the failed cuts will be retried, or nothing when there are none. */
    std::optional<juce::File> getRetryFolder() const;

private:
    struct ExportBatch
    {
        std::vector<Region> cuts;
        juce::File folder;
    };

    void timerCallback() override;
    void checkFolder (const juce::File& folder, std::function<void (bool)> onFinished);
    void openFolderChooser (const juce::File& initialFolder, std::vector<Region> cuts = {});
    void showFolder (bool available);
    void beginExport (ExportBatch);
    void exportFinished (const ExportBatch&, const std::vector<ExportResult>&);

    juce::Component& owner;
    const juce::File source;
    const juce::File exportSettingsFile;
    std::optional<SourceVersion> sourceVersion;
    juce::ThreadPool& fileJobs;
    std::atomic_bool& cancelFileJobs;

    std::unique_ptr<juce::FileChooser> chooser;
    bool choosing = false;
    struct FolderCheck;
    std::unique_ptr<FolderCheck> folderCheck;
    bool exporting = false;
    bool useSessionFolder = false;
    juce::File exportFolder;
    std::optional<ExportBatch> retryBatch;
    std::function<void()> closeAfterExport;

    JUCE_DECLARE_WEAK_REFERENCEABLE (ExportController)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ExportController)
};

} // namespace cratesnip
