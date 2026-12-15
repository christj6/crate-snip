#include "EditorComponent.h"

#include <functional>
#include <iostream>

namespace
{

bool writeTrack (const juce::File& file)
{
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                   .withSampleRate (48000)
                                                   .withNumChannels (1)
                                                   .withBitsPerSample (24));
    juce::AudioBuffer<float> samples (1, 16);
    samples.clear();
    return writer != nullptr && writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples());
}

bool saveDefaultFolder (const juce::File& file, const juce::File& folder)
{
    juce::PropertiesFile::Options options;
    options.millisecondsBeforeSaving = -1;
    juce::PropertiesFile settings (file, options);
    settings.setValue ("exportFolder", folder.getFullPathName());
    return settings.saveIfNeeded();
}

cratesnip::WaveformView* findWaveform (juce::Component& editor)
{
    for (auto* child : editor.getChildren())
        if (auto* waveform = dynamic_cast<cratesnip::WaveformView*> (child))
            return waveform;
    return nullptr;
}

juce::TextButton* findButton (juce::Component& editor, const juce::String& text)
{
    for (auto* child : editor.getChildren())
        if (auto* button = dynamic_cast<juce::TextButton*> (child); button != nullptr && button->getButtonText() == text)
            return button;
    return nullptr;
}

juce::TextEditor* findFilename (juce::Component& editor)
{
    for (auto* child : editor.getChildren())
        if (auto* field = dynamic_cast<juce::TextEditor*> (child); field != nullptr && field->getTitle() == "WAV filename")
            return field;
    return nullptr;
}

void testFilenameUndo (juce::Component& editor, const std::function<bool (bool, const char*)>& check)
{
    auto* waveform = findWaveform (editor);
    auto* remove = findButton (editor, "Remove region");
    auto* filename = findFilename (editor);
    juce::ListBox* list = nullptr;
    for (auto* child : editor.getChildren())
        if (auto* rows = dynamic_cast<juce::ListBox*> (child); rows != nullptr && rows->getTitle() == "Regions")
            list = rows;

    if (! check (waveform != nullptr && waveform->onRegionCreated && waveform->onRegionSelected
                 && filename != nullptr && filename->onTextChange && list != nullptr && list->getListBoxModel() != nullptr
                 && remove != nullptr && remove->onClick, "find the filename and region editing controls"))
        return;

    const auto rename = [&] (const juce::String& name)
    {
        filename->setHighlightedRegion ({ 0, filename->getTotalNumChars() });
        filename->insertTextAtCaret (name);
        filename->onTextChange(); // Apply JUCE's queued callback before switching rows in this test.
    };
    const auto undo = [&]
    {
        if (! filename->undo())
            return false;
        filename->onTextChange();
        return true;
    };
    auto* model = list->getListBoxModel();
    const auto bothCutsAreNamedKick = [&]
    {
        return model->getNameForRow (0) == "kick.wav" && model->getNameForRow (1) == "kick.wav";
    };

    waveform->onRegionCreated ({ 0, 4 });
    rename ("kick");
    waveform->onRegionCreated ({ 4, 8 });
    const auto suggestedName = filename->getText();
    rename ("kick");
    waveform->onRegionSelected (1);
    check (undo() && filename->getText() == suggestedName, "reselecting the same cut preserves filename undo");
    check (filename->redo(), "redo the second cut's rename");
    filename->onTextChange();
    check (bothCutsAreNamedKick(), "give both cuts the same filename");

    list->selectRow (0);
    check (! undo(), "switching between equally named cuts clears the previous cut's undo history");
    check (bothCutsAreNamedKick(), "undo leaves both names intact after switching cuts");

    rename ("snare");
    rename ("kick");
    remove->onClick();
    check (model->getNumRows() == 1 && list->getSelectedRow() == 0 && filename->getText() == "kick",
           "deleting the selected cut selects the equally named cut that moved into its row");
    check (! undo(), "deleting a cut clears its filename undo history even if the selected row stays the same");
    check (model->getNameForRow (0) == "kick.wav", "undo leaves the surviving cut's name intact");
}

bool showsFolder (const juce::Component& editor, const juce::File& folder)
{
    for (const auto* child : editor.getChildren())
        if (const auto* label = dynamic_cast<const juce::Label*> (child))
            if (const auto text = label->getText(); text.startsWith ("Export folder"))
                return text.contains (folder.getFullPathName());
    return false;
}

class EditorTestTimer final : private juce::Timer
{
public:
    explicit EditorTestTimer (std::function<bool()> stepToRun) : step (std::move (stepToRun)) {}

    bool run()
    {
        deadline = juce::Time::getMillisecondCounterHiRes() + 5000.0;
        startTimer (10);
        juce::MessageManager::getInstance()->runDispatchLoop();
        return completed;
    }

private:
    void timerCallback() override
    {
        completed = step();
        if (! completed && juce::Time::getMillisecondCounterHiRes() < deadline)
            return;
        stopTimer();
        juce::MessageManager::getInstance()->stopDispatchLoop();
    }

    std::function<bool()> step;
    double deadline = 0.0;
    bool completed = false;
};

} // namespace

int runEditorComponentTests()
{
    const juce::ScopedJuceInitialiser_GUI gui;
    int failures = 0;
    const auto check = [&] (bool ok, const char* description)
    {
        if (! ok)
        {
            ++failures;
            std::cerr << "FAIL: " << description << '\n';
        }
        return ok;
    };

    juce::TemporaryFile track (".wav"), settings (".settings"), originalDirectory (".exports"), newDirectory (".exports");
    const auto originalFolder = originalDirectory.getFile();
    const auto newFolder = newDirectory.getFile();
    if (! check (originalFolder.createDirectory().wasOk() && newFolder.createDirectory().wasOk()
                 && writeTrack (track.getFile()) && saveDefaultFolder (settings.getFile(), originalFolder),
                 "prepare audio, settings, and destinations for the editor folder test"))
        return failures;

    cratesnip::LaunchRequest request;
    request.file = track.getFile();
    const auto name = request.suggestedFilename (1);
    const auto expected = originalFolder.getChildFile (name);
    const auto redirected = newFolder.getChildFile (name);
    const auto editedAfterClick = originalFolder.getChildFile ("edited-after-click.wav");
    const juce::ScopeGuard cleanExports { [&]
    {
        expected.deleteFile();
        redirected.deleteFile();
        editedAfterClick.deleteFile();
    } };

    cratesnip::EditorComponent first (request, settings.getFile());
    auto* firstWaveform = findWaveform (first);
    auto* exportButton = findButton (first, "Export All");
    auto* firstFolderButton = findButton (first, "Export folder...");
    auto* firstFilename = findFilename (first);
    if (! check (firstWaveform != nullptr && firstWaveform->onRegionCreated && firstWaveform->onRegionResized
                 && exportButton != nullptr && exportButton->onClick && firstFolderButton != nullptr
                 && firstFilename != nullptr && firstFilename->onTextChange,
                 "find the editor's region and export actions"))
        return failures;

    std::unique_ptr<cratesnip::EditorComponent> second;
    bool exportStarted = false;
    first.startLoading();

    EditorTestTimer timer ([&]
    {
        if (second == nullptr)
        {
            if (! firstWaveform->hasTrack() || ! firstFolderButton->isEnabled())
                return false;
            if (! check (showsFolder (first, originalFolder), "the first window displays the original default folder")
                || ! check (saveDefaultFolder (settings.getFile(), newFolder), "save a different default folder"))
                return true;

            second = std::make_unique<cratesnip::EditorComponent> (request, settings.getFile());
            second->startLoading();
        }

        if (! exportStarted)
        {
            auto* secondWaveform = findWaveform (*second);
            if (! check (secondWaveform != nullptr, "find the waveform in the newly opened window"))
                return true;
            if (! secondWaveform->hasTrack())
                return false;

            check (showsFolder (*second, newFolder), "a newly opened window displays the updated default folder");
            testFilenameUndo (*second, check);
            if (! check (showsFolder (first, originalFolder), "the first window still displays its own folder before exporting"))
                return true;
            firstWaveform->onRegionCreated ({ 0, 8 });
            if (! check (exportButton->isEnabled(), "enable Export All with a marked cut"))
                return true;
            exportButton->onClick();
            // Change both the cut and its name before the folder result can reach the UI.
            firstFilename->setText ("edited-after-click", false);
            firstFilename->onTextChange();
            firstWaveform->onRegionResized (0, { 0, 4 });
            exportStarted = true;
        }

        if (! expected.existsAsFile() && ! redirected.existsAsFile() && ! editedAfterClick.existsAsFile())
            return false;

        check (showsFolder (first, originalFolder), "Export All keeps the first window's displayed folder");
        check (expected.existsAsFile() && ! redirected.existsAsFile(),
               "the first window exports only to its displayed folder after the default changes");
        auto stream = expected.createInputStream();
        juce::WavAudioFormat wav;
        const auto saved = std::unique_ptr<juce::AudioFormatReader> (
            stream != nullptr ? wav.createReaderFor (stream.release(), true) : nullptr);
        check (saved != nullptr && saved->lengthInSamples == 8 && ! editedAfterClick.existsAsFile(),
               "Export All saves the name and bounds captured before checking the folder");
        return true;
    });
    check (timer.run(), "the offscreen editor test opens both tracks and finishes exporting");
    return failures;
}
