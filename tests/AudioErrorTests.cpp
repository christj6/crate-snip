#include "RegionAudioTestHelpers.h"
#include "DecodedAudio.h"
#include "RegionAudio.h"
#include "RegionExport.h"
#include "RegionPreview.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <string>

namespace region_tests
{
namespace
{

#if JUCE_USE_MP3AUDIOFORMAT
// Points the temporary folder at one that doesn't exist, so no decoder can create its PCM cache.
class MissingTempFolder
{
public:
    explicit MissingTempFolder (const juce::File& missing)
    {
        std::array<wchar_t, 32768> previous {};
        const auto length = GetEnvironmentVariableW (L"TMP", previous.data(), static_cast<DWORD> (previous.size()));
        hadValue = length > 0;
        original.assign (previous.data(), length);
        SetEnvironmentVariableW (L"TMP", missing.getFullPathName().toWideCharPointer());
    }

    ~MissingTempFolder() { SetEnvironmentVariableW (L"TMP", hadValue ? original.c_str() : nullptr); }

    MissingTempFolder (const MissingTempFolder&) = delete;
    MissingTempFolder& operator= (const MissingTempFolder&) = delete;

private:
    std::wstring original;
    bool hadValue = false;
};

// Silent 128 kbps frames at 44.1 kHz, or 64 kbps frames at 22.05 kHz.
bool writeSilentMp3 (const juce::File& file, bool lowRate)
{
    constexpr int frames = 50;
    const auto frameBytes = lowRate ? 208 : 417;
    const std::array<juce::uint8, 4> header { 0xff, static_cast<juce::uint8> (lowRate ? 0xf3 : 0xfb),
                                             static_cast<juce::uint8> (lowRate ? 0x80 : 0x90), 0x00 };
    juce::MemoryBlock data (static_cast<size_t> (frames * frameBytes), true);
    auto* bytes = static_cast<juce::uint8*> (data.getData());
    for (int frame = 0; frame < frames; ++frame)
        std::copy (header.begin(), header.end(), bytes + frame * frameBytes);
    return file.replaceWithData (data.getData(), data.getSize());
}

void testMissingTempFolder (const juce::File& folder, const Check& check)
{
    const juce::TemporaryFile standard (".mp3"), lowRate (".mp3");
    check (writeSilentMp3 (standard.getFile(), false) && writeSilentMp3 (lowRate.getFile(), true), "write the MP3 fixtures");
    const auto version = cratesnip::SourceFileAccess (standard.getFile()).version();
    if (! version)
    {
        check (false, "capture the MP3 version");
        return;
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::vector<cratesnip::Region> cuts { { { 10000, 14000 }, "no-temp.wav", {} } };
    const auto namesTempFolder = [] (const juce::String& error) { return error.contains ("Could not write temporary audio"); };

    {
        const MissingTempFolder noTemp (folder.getChildFile ("missing"));
        const auto exported = cratesnip::exportRegions (standard.getFile(), *version, cuts, folder);
        check (exported.size() == 1 && namesTempFolder (exported[0].error) && exported[0].file == juce::File(),
               "an MP3 export that can't use the temporary folder says so");

        const auto preview = cratesnip::openVerifiedPreview (formats, standard.getFile(), version, cuts[0].frames, false);
        check (preview.source == nullptr && namesTempFolder (preview.error),
               "an MP3 preview that can't use the temporary folder says so");

        cratesnip::AudioOpenError failure;
        check (cratesnip::openAudioReader (formats, lowRate.getFile(), nullptr, &failure) == nullptr
               && namesTempFolder (failure.message),
               "a low-rate MP3 that can't use the temporary folder says so");
    }

    const auto exported = cratesnip::exportRegions (standard.getFile(), *version, cuts, folder);
    check (exported.size() == 1 && exported[0].error.isEmpty(), "the same MP3 cut exports once the temporary folder works");
    for (const auto& result : exported)
        result.file.deleteFile();
    check (cratesnip::openAudioReader (formats, lowRate.getFile()) != nullptr,
           "the same low-rate MP3 opens once the temporary folder works");
}
#endif

// Changes the source while the decoder is opening it, then fails to decode it.
class ChangeOnDecoderOpen final : public juce::WavAudioFormat
{
public:
    explicit ChangeOnDecoderOpen (const juce::File& source) : file (source) {}

    juce::AudioFormatReader* createReaderFor (juce::InputStream*, bool) override
    {
        file.appendText ("changed");
        return nullptr;
    }

private:
    const juce::File file;
};

void testSourceChangedWhileOpening (const Check& check)
{
    const juce::TemporaryFile source (".wav");
    check (source.getFile().replaceWithText ("not audio"), "write the changing source");

    juce::AudioFormatManager unchanged;
    unchanged.registerFormat (new juce::WavAudioFormat(), true);
    cratesnip::AudioOpenError failure;
    check (cratesnip::openAudioReader (unchanged, source.getFile(), nullptr, &failure) == nullptr && failure.message.isEmpty(),
           "an unreadable file that hasn't changed is left to the general decode error");

    juce::AudioFormatManager changing;
    changing.registerFormat (new ChangeOnDecoderOpen (source.getFile()), true);
    check (cratesnip::openAudioReader (changing, source.getFile(), nullptr, &failure) == nullptr
           && failure.message == cratesnip::sourceUnavailable,
           "a source that changes while it's opening isn't reported as undecodable");
}

class FailingReader final : public juce::AudioFormatReader
{
public:
    FailingReader() : AudioFormatReader (nullptr, "Failing reader")
    {
        sampleRate = 44100.0;
        numChannels = 2;
        lengthInSamples = 1000;
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples (int* const*, int, int, juce::int64, int) override { return false; }
};

void testUnreadableExport (const juce::File& folder, const Check& check)
{
    const auto target = folder.getChildFile ("unreadable.wav");
    const auto result = cratesnip::exportRegion (std::make_unique<FailingReader>(), { 0, 500 }, target);
    check (result.error == "Could not read the selected region." && ! target.exists(),
           "a failed read during export isn't reported as a failed write");
}

} // namespace

void testAudioErrors (const juce::File& folder, const Check& check)
{
   #if JUCE_USE_MP3AUDIOFORMAT
    testMissingTempFolder (folder, check);
   #endif
    testSourceChangedWhileOpening (check);
    testUnreadableExport (folder, check);
}

} // namespace region_tests
