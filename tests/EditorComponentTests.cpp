#include "EditorComponent.h"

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

juce::TextButton* findExportButton (juce::Component& editor)
{
    for (auto* child : editor.getChildren())
        if (auto* button = dynamic_cast<juce::TextButton*> (child); button != nullptr && button->getButtonText() == "Export All")
            return button;
    return nullptr;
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
    const juce::ScopeGuard cleanExports { [&]
    {
        expected.deleteFile();
        redirected.deleteFile();
    } };

    cratesnip::EditorComponent first (request, settings.getFile());
    auto* firstWaveform = findWaveform (first);
    auto* exportButton = findExportButton (first);
    if (! check (firstWaveform != nullptr && firstWaveform->onRegionCreated
                 && exportButton != nullptr && exportButton->onClick,
                 "find the editor's region and export actions"))
        return failures;

    std::unique_ptr<cratesnip::EditorComponent> second;
    bool exportStarted = false;
    first.startLoading();

    EditorTestTimer timer ([&]
    {
        if (second == nullptr)
        {
            if (! firstWaveform->hasTrack())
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
            if (! check (showsFolder (first, originalFolder), "the first window still displays its own folder before exporting"))
                return true;
            firstWaveform->onRegionCreated ({ 0, 8 });
            if (! check (exportButton->isEnabled(), "enable Export All with a marked cut"))
                return true;
            exportButton->onClick();
            exportStarted = true;
        }

        if (! expected.existsAsFile() && ! redirected.existsAsFile())
            return false;

        check (showsFolder (first, originalFolder), "Export All keeps the first window's displayed folder");
        check (expected.existsAsFile() && ! redirected.existsAsFile(),
               "the first window exports only to its displayed folder after the default changes");
        return true;
    });
    check (timer.run(), "the offscreen editor test opens both tracks and finishes exporting");
    return failures;
}
