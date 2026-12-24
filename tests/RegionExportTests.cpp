#include "RegionAudioTestHelpers.h"
#include "RegionExport.h"

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <vector>

namespace region_tests
{
namespace
{
void testLongPaths (const juce::File& source, cratesnip::FrameRange region,
                    const juce::File& folder, const Check& check)
{
    const auto folderLength = static_cast<int> (std::wcslen (folder.getFullPathName().toWideCharPointer()));
    const auto stemLength = 259 - folderLength - 1 - 4;
    const auto stem = juce::String::repeatedString ("x", stemLength);
    const auto target = folder.getChildFile (stem + ".wav");
    const auto initial = cratesnip::exportRegion (openWav (source), region, target);
    check (initial.error.isEmpty() && initial.file == target && target.existsAsFile(),
           "an export path of 259 UTF-16 units still works");
    const auto duplicate = cratesnip::exportRegion (openWav (source), region, target);
    check (duplicate.error.startsWith ("The export path is too long.")
           && target.existsAsFile() && folder.getNumberOfChildFiles (juce::File::findFiles) == 1,
           "a collision suffix that exceeds the path limit reports the length error");
    target.deleteFile();

    const auto wideStem = stem.dropLastCharacters (1) + juce::String::charToString (0x1f3b5);
    const auto wideTarget = folder.getChildFile (wideStem + ".wav");
    const auto wideResult = cratesnip::exportRegion (openWav (source), region, wideTarget);
    check (wideResult.error.startsWith ("The export path is too long.")
           && folder.getNumberOfChildFiles (juce::File::findFiles) == 0,
           "export path length counts both UTF-16 units of supplementary characters");
    if (wideResult.file == wideTarget)
        wideResult.file.deleteFile();

    const auto deepFolder = folder.getChildFile (juce::String::repeatedString ("d", 249 - folderLength - 1));
    const auto extendedDeepFolder = juce::File::createFileWithoutCheckingPath (R"(\\?\)" + deepFolder.getFullPathName());
    check (extendedDeepFolder.createDirectory().wasOk(), "create a deep export folder");

    // Only the finished WAV fits MAX_PATH. The temporary path and the cleanup wildcard need the prefix.
    const auto deepTarget = deepFolder.getChildFile ("short.wav");
    const auto deepStale = extendedDeepFolder.getChildFile (".cratesnip-" + juce::Uuid().toString() + ".tmp");
    check (deepStale.replaceWithText ("partial"), "create a leftover export with a long path");
    const auto deepVersion = cratesnip::SourceFileAccess (source).version();
    const auto deepResults = deepVersion ? cratesnip::exportRegions (source, *deepVersion,
                                                                     { { region, "short.wav", {} } }, deepFolder)
                                         : std::vector<cratesnip::ExportResult>();
    check (deepResults.size() == 1 && deepResults.front().error.isEmpty() && deepResults.front().file == deepTarget
           && deepTarget.existsAsFile(), "export a WAV at the path limit using an extended-length temporary path");
    check (! deepStale.exists() && extendedDeepFolder.getNumberOfChildFiles (juce::File::findFiles) == 1,
           "remove stale temporary exports when the cleanup wildcard exceeds MAX_PATH");
    deepTarget.deleteFile();
    deepStale.deleteFile();
    extendedDeepFolder.deleteFile();
}

void testLeftoverExports (const juce::File& folder, const Check& check)
{
    // Unfinished exports left by a power loss are removed. Others' names and open files are kept.
    const auto stale = folder.getChildFile (".cratesnip-" + juce::Uuid().toString() + ".tmp");
    const auto inProgress = folder.getChildFile (".cratesnip-" + juce::Uuid().toString() + ".tmp");
    const auto unrelated = folder.getChildFile (".cratesnip-notes.tmp");
    check (stale.replaceWithText ("partial") && inProgress.replaceWithText ("partial")
           && unrelated.replaceWithText ("keep"), "create leftover export fixtures");
    {
        juce::FileOutputStream held (inProgress); // Opened without delete sharing, like a running export.
        check (held.openedOk() && cratesnip::deleteLeftoverExports (folder) == 1,
               "delete exactly one leftover temporary export");
    }
    check (! stale.exists() && inProgress.existsAsFile() && unrelated.existsAsFile(),
           "keep open temporary exports and files with other names");
    inProgress.deleteFile();
    unrelated.deleteFile();
}

void testRetry (const juce::File& source, const cratesnip::SourceVersion& version,
                const juce::File& folder, const Check& check)
{
    const std::vector<cratesnip::Region> retryCuts {
        { { 0, 3 }, "First.wav", "First" },
        { { 2, 7 }, "Retry.wav", "Retry" },
        { { 7, 12 }, "Last.wav", "Last" }
    };
    const auto exportCut = [&] (size_t index)
    {
        const auto& cut = retryCuts[index];
        return cratesnip::exportRegion (openWav (source), cut.frames,
                                         folder.getChildFile (cratesnip::regionFilename (cut)));
    };

    const auto first = exportCut (0);
    juce::TemporaryFile parkedFolder (".batch");
    const auto parked = folder.moveFileTo (parkedFolder.getFile());
    const auto failed = exportCut (1);
    const auto restored = parked && parkedFolder.getFile().moveFileTo (folder);
    const auto last = exportCut (2);
    const std::vector<cratesnip::ExportResult> results { first, failed, last };
    check (parked && restored && first.error.isEmpty() && failed.error.isNotEmpty() && last.error.isEmpty()
           && folder.getNumberOfChildFiles (juce::File::findFiles, "*.wav") == 2,
           "a temporarily unavailable export folder leaves two completed cuts and one failure");

    const auto pending = cratesnip::failedExportCuts (retryCuts, results);
    check (pending.size() == 1 && pending[0].frames == retryCuts[1].frames && pending[0].name == retryCuts[1].name,
           "retry keeps only the original failed cut and name");

    const auto retried = cratesnip::exportRegions (source, version, pending, folder);
    check (retried.size() == 1 && retried[0].error.isEmpty() && retried[0].file == folder.getChildFile ("Retry.wav")
           && folder.getNumberOfChildFiles (juce::File::findFiles, "*.wav") == 3
           && first.file.existsAsFile() && last.file.existsAsFile(),
           "retry creates exactly one WAV and preserves both completed exports");
    check (cratesnip::failedExportCuts (pending, retried).empty(), "a successful retry clears the failed cuts");

    for (const auto& result : results)
        if (result.file.getParentDirectory() == folder)
            result.file.deleteFile();
    for (const auto& result : retried)
        if (result.file.getParentDirectory() == folder)
            result.file.deleteFile();
}

void testReplacedSource (const juce::File& source, const cratesnip::SourceVersion& version,
                         const std::vector<cratesnip::Region>& cuts, const juce::File& folder, const Check& check)
{
    juce::TemporaryFile renamedSource (".wav");
    const auto replaced = source.moveFileTo (renamedSource.getFile())
                       && renamedSource.getFile().copyFileTo (source);
    check (replaced, "replace source fixture with an equal-length file");
    if (replaced)
    {
        const auto stale = cratesnip::exportRegions (source, version, cuts, folder);
        check (stale.size() == cuts.size()
               && std::all_of (stale.begin(), stale.end(), [] (const auto& item)
                              { return item.error == cratesnip::sourceUnavailable; }),
               "a replacement source at the same path requires reopening");
        check (folder.getNumberOfChildFiles (juce::File::findFiles) == 0,
               "a replacement source produces no exports");
    }
}
} // namespace

void testExportPaths (const juce::File& source, cratesnip::FrameRange region,
                      const juce::File& folder, const Check& check)
{
    juce::TemporaryFile cancelledTarget (".wav");
    const std::atomic_bool cancel { true };
    const auto cancelled = cratesnip::exportRegion (openWav (source), region, cancelledTarget.getFile(), &cancel);
    check (cancelled.error.isNotEmpty() && ! cancelledTarget.getFile().exists(),
           "cancelled export leaves no destination file");

    testLongPaths (source, region, folder, check);
    testLeftoverExports (folder, check);
}

void testBatchExport (const juce::File& source, const cratesnip::SourceVersion& version,
                      const juce::File& folder, const Check& check)
{
    const std::vector<cratesnip::Region> cuts {
        { { 0, 3 }, "Artist - Title - 01.wav", "Shared" },
        { { 0, 20 }, "Artist - Title - 02.wav", "Invalid range" },
        { { 7, 12 }, "Artist - Title - 03.wav", "Shared.wav" }
    };
    const auto batch = cratesnip::exportRegions (source, version, cuts, folder);
    check (batch.size() == 3, "one result for each cut");
    if (batch.size() == 3)
    {
        check (batch[0].error.isEmpty() && batch[1].error.isNotEmpty() && batch[2].error.isEmpty(),
               "a failed range does not prevent exporting the other cuts");
        check (batch[0].file.getParentDirectory() == folder && batch[2].file.getParentDirectory() == folder,
               "batch uses the chosen folder for all files");
        check (batch[0].file.getFileName() == "Shared.wav" && batch[2].file != batch[0].file,
               "duplicate edited filenames stay distinct");
        const auto first = openWav (batch[0].file);
        const auto last = openWav (batch[2].file);
        check (first != nullptr && first->lengthInSamples == 3 && last != nullptr && last->lengthInSamples == 5,
               "non-adjacent cuts keep their independent lengths");
    }
    for (const auto& item : batch)
        if (item.file.getParentDirectory() == folder)
            item.file.deleteFile();

    testRetry (source, version, folder, check);
    testReplacedSource (source, version, cuts, folder, check);
}
} // namespace region_tests
