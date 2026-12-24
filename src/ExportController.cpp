#include "ExportController.h"

#include <juce_data_structures/juce_data_structures.h>

#include <system_error>
#include <thread>

namespace cratesnip
{

namespace
{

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

bool saveExportFolder (const juce::File& settingsFile, const juce::File& folder)
{
    auto settings = openExportSettings (settingsFile);
    settings.setValue ("exportFolder", folder.getFullPathName());
    return settings.saveIfNeeded();
}

} // namespace

juce::File loadExportFolder (const juce::File& settingsFile)
{
    const auto settings = openExportSettings (settingsFile);
    const auto path = settings.getValue ("exportFolder");
    return juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File();
}

struct ExportController::FolderCheck
{
    enum class Result { pending, available, unavailable };

    std::shared_ptr<std::atomic<Result>> result = std::make_shared<std::atomic<Result>> (Result::pending);
    std::function<void (bool)> onFinished;
    double startedAtMs = juce::Time::getMillisecondCounterHiRes();
    std::optional<juce::String> previousStatus;
};

ExportController::ExportController (juce::Component& dialogOwner, juce::File sourceFile, juce::File settingsFile,
                                    juce::ThreadPool& jobs, std::atomic_bool& cancelJobs)
    : owner (dialogOwner), source (std::move (sourceFile)), exportSettingsFile (std::move (settingsFile)),
      fileJobs (jobs), cancelFileJobs (cancelJobs)
{
}

ExportController::~ExportController()
{
    cancelFolderSelection();
}

void ExportController::cancelFolderSelection()
{
    stopTimer();
    folderCheck.reset();
    chooser.reset();
}

void ExportController::setInitialFolder (juce::File folder)
{
    exportFolder = std::move (folder);
    showFolder (true);
    checkFolder (exportFolder, [this] (bool available) { showFolder (available); });
}

void ExportController::cancelThenClose (std::function<void()> close)
{
    closeAfterExport = std::move (close);
    cancelFileJobs.store (true);
}

std::optional<juce::File> ExportController::getRetryFolder() const
{
    if (retryBatch)
        return retryBatch->folder;
    return {};
}

void ExportController::showFolder (bool available)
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
    onFolderChanged (description);
}

void ExportController::exportAll (const std::vector<Region>& regions)
{
    if (regions.empty() || choosing || exporting)
        return;

    const auto folder = exportFolder;
    checkFolder (folder, [this, folder, cuts = regions] (bool available) mutable
    {
        showFolder (available);
        if (available)
            beginExport ({ std::move (cuts), folder });
        else
            openFolderChooser (source.getParentDirectory(), std::move (cuts));
    });
}

void ExportController::retryFailed()
{
    if (retryBatch)
        beginExport (*retryBatch);
}

void ExportController::chooseFolder()
{
    if (choosing || exporting)
        return;

    const auto folder = exportFolder;
    checkFolder (folder, [this, folder] (bool available)
    {
        showFolder (available);
        openFolderChooser (available ? folder : source.getParentDirectory());
    });
}

void ExportController::checkFolder (const juce::File& folder, std::function<void (bool)> onFinished)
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
        onStatus ("Could not start the export folder check. Try again.");
        onStateChanged();
        return;
    }

    folderCheck = std::move (check);
    choosing = true;
    onStateChanged();
    startTimer (20);
}

void ExportController::timerCallback()
{
    if (isClosePromptOpen())
        return;

    static constexpr auto checkingMessage = "Checking the export folder...";
    const auto result = folderCheck->result->load();
    if (result == FolderCheck::Result::pending)
    {
        if (! folderCheck->previousStatus && juce::Time::getMillisecondCounterHiRes() - folderCheck->startedAtMs >= 300.0)
        {
            folderCheck->previousStatus = getStatus();
            onStatus (checkingMessage);
        }
        return;
    }

    stopTimer();
    auto completed = std::move (folderCheck);
    choosing = false;
    if (completed->previousStatus && getStatus() == checkingMessage)
        onStatus (*completed->previousStatus);
    onStateChanged();
    completed->onFinished (result == FolderCheck::Result::available);
}

void ExportController::openFolderChooser (const juce::File& initialFolder, std::vector<Region> cuts)
{
    if (choosing || exporting)
        return;

    chooser = std::make_unique<juce::FileChooser> ("Choose export folder", initialFolder, "*", false, false, &owner);
    choosing = true;
    onStateChanged();

    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::WeakReference<ExportController> (this), cuts = std::move (cuts)]
                          (const auto& dialog) mutable
                          {
                              if (safe == nullptr)
                                  return;

                              safe->choosing = false;
                              const auto folder = dialog.getResult();
                              if (folder == juce::File())
                              {
                                  safe->onStateChanged();
                                  return;
                              }

                              safe->checkFolder (folder, [safe, folder, cuts = std::move (cuts)] (bool available) mutable
                              {
                                  if (! available)
                                  {
                                      safe->onStatus ("The selected export folder is unavailable.");
                                      return;
                                  }

                                  safe->exportFolder = folder;
                                  safe->useSessionFolder = ! saveExportFolder (safe->exportSettingsFile, folder);
                                  safe->showFolder (true);
                                  safe->onStatus ({});
                                  if (! cuts.empty())
                                      safe->beginExport ({ std::move (cuts), folder });
                              });
                          });
}

void ExportController::beginExport (ExportBatch batch)
{
    if (batch.cuts.empty() || ! sourceVersion || choosing || exporting)
        return;

    retryBatch.reset();
    exporting = true;
    onStateChanged();
    const auto count = batch.cuts.size();
    onStatus ("Exporting " + juce::String (count) + (count == 1 ? " region..." : " regions..."));
    fileJobs.addJob ([safe = juce::WeakReference<ExportController> (this), source = source,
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

void ExportController::exportFinished (const ExportBatch& batch, const std::vector<ExportResult>& results)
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
    onStatus (summary);
    onStateChanged();
    if (! errors.isEmpty())
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                               "Some regions could not be exported",
                                               summary + "\n\n" + errors.joinIntoString ("\n")
                                               + "\n\nRetry failed cuts uses the original filenames and folder. "
                                                 "Use it after fixing a temporary problem, such as reconnecting the drive."
                                                 "\n\nTo use a different filename or folder, make the change and click Export All. "
                                                 "Exporting to the same folder again can create numbered copies.");
}

} // namespace cratesnip
