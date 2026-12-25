#include "RegionAudioTestHelpers.h"
#include "AudioFormats.h"
#include "RegionAudio.h"
#include "RegionExport.h"
#include "RegionPreview.h"

#include <iostream>
#include <utility>

namespace
{
using namespace region_tests;

class ReplaceOnDecoderOpen final : public juce::WavAudioFormat
{
public:
    explicit ReplaceOnDecoderOpen (std::function<void()> replace) : replaceFile (std::move (replace)) {}

    bool canHandleFile (const juce::File& file) override
    {
        if (! juce::WavAudioFormat::canHandleFile (file))
            return false;

        // A path-based reader would open the replacement after this format check.
        replaceFile();
        return true;
    }

private:
    std::function<void()> replaceFile;
};

bool writeFixture (const juce::File& source, juce::AudioBuffer<float>& fixture, const Check& check)
{
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> sink = source.createOutputStream();
    if (sink == nullptr)
    {
        check (false, "create region test fixture");
        return false;
    }
    auto writer = wav.createWriterFor (sink, juce::AudioFormatWriterOptions()
                                                .withSampleRate (48000)
                                                .withNumChannels (2)
                                                .withBitsPerSample (24));
    for (int frame = 0; frame < fixture.getNumSamples(); ++frame)
    {
        const auto sample = static_cast<float> (frame + 1) / 16.0f;
        fixture.setSample (0, frame, sample);
        fixture.setSample (1, frame, -sample);
    }
    if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (fixture, 0, fixture.getNumSamples()))
    {
        check (false, "write region test fixture");
        return false;
    }
    return true;
}

void testChannelLimits (const juce::File& source, cratesnip::FrameRange region, const Check& check)
{
    check (! cratesnip::isSupportedChannelCount (0), "zero channels are rejected");
    check (cratesnip::isSupportedChannelCount (cratesnip::maxSupportedChannels), "the channel limit is inclusive");
    auto oversizedReader = openWav (source);
    auto oversizedPreviewReader = openWav (source);
    if (oversizedReader != nullptr && oversizedPreviewReader != nullptr)
    {
        oversizedReader->numChannels = cratesnip::maxSupportedChannels + 1;
        oversizedPreviewReader->numChannels = oversizedReader->numChannels;
        juce::TemporaryFile rejected (".wav");
        const auto result = cratesnip::exportRegion (std::move (oversizedReader), region, rejected.getFile());
        check (result.error == cratesnip::unsupportedChannelCount && ! rejected.getFile().exists(),
               "oversized channel count is rejected before the writer opens");
        check (cratesnip::makePreviewSource (std::move (oversizedPreviewReader), region, false) == nullptr,
               "oversized channel count is rejected before preview");
    }
    else
    {
        check (false, "open channel validation fixtures");
    }
}

void testFormatRules (const juce::File& source, const Check& check)
{
    const auto named = [&] (const char* extension) { return source.withFileExtension (extension); };

    check (cratesnip::hasMp3Extension (named (".MP3")) && ! cratesnip::hasMp3Extension (named (".mp2"))
           && ! cratesnip::hasMp3Extension (named ("")),
           "only .mp3 files, in any case, use the MP3 path");

    for (const auto* extension : { ".m4a", ".MP4" })
        check (cratesnip::hasMp4Extension (named (extension)) && cratesnip::hasAacCandidateExtension (named (extension)),
               "an MP4 container goes to the AAC decoder and can record padding");
    for (const auto* extension : { ".aac", ".ADTS" })
        check (! cratesnip::hasMp4Extension (named (extension)) && cratesnip::hasAacCandidateExtension (named (extension)),
               "raw AAC goes to the AAC decoder without MP4 padding records");
    for (const auto* extension : { ".mp3", ".wav", ".flac", "" })
        check (! cratesnip::hasMp4Extension (named (extension)) && ! cratesnip::hasAacCandidateExtension (named (extension)),
               "other files don't go to the AAC decoder");

    if (const auto wav = openWav (source))
        check (cratesnip::isWavReader (*wav) && ! cratesnip::isAiffReader (*wav) && ! cratesnip::isFlacReader (*wav),
               "a WAV reader is recognized by its decoder");
    else
        check (false, "open the format rules fixture");
}

void testOpenErrors (const juce::File& source, const Check& check)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    const auto unknown = cratesnip::describeAudioOpenFailure (formats, source.withFileExtension (".WV"));
    check (unknown.decoders.isEmpty() && unknown.message.contains ("no decoder for .wv"),
           "an unsupported extension has a no-decoder explanation");

    const auto aac = cratesnip::describeAudioOpenFailure (formats, source.withFileExtension (".m4a"));
    check (aac.decoders.contains ("Windows Media Foundation") && aac.message.contains (aac.decoders),
           "a rejected M4A names the Windows AAC reader");

    const auto noExtension = cratesnip::describeAudioOpenFailure (formats, source.withFileExtension (""));
    check (noExtension.decoders.isEmpty() && noExtension.message.contains ("file extension"),
           "a file without an extension has its own explanation");

    if (auto unusable = openWav (source))
    {
        unusable->lengthInSamples = 0;
        const auto error = cratesnip::describeAudioOpenFailure (formats, source, unusable.get());
        check (error.decoders == unusable->getFormatName() && error.message.contains ("usable audio stream")
               && error.message.contains (error.decoders),
               "a decoder that opened the file can be named when it has no usable audio stream");
    }
    else
    {
        check (false, "open the diagnostic fixture");
    }
}

void testSourceSharing (const juce::File& source, const cratesnip::SourceVersion& version,
                        cratesnip::FrameRange region, const juce::File& folder, const Check& check)
{
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const auto verified = cratesnip::openVerifiedPreview (formats, source, version, region, false);
        juce::FileOutputStream tagWriter (source);
        check (verified.source != nullptr && tagWriter.openedOk(),
               "an actual preview lets another program open the file for writing");
    }
    {
        const cratesnip::SourceFileAccess access (source);
        juce::FileOutputStream tagWriter (source);
        check (access.version() == version && ! tagWriter.openedOk(), "export access keeps the source unchanged");
    }
    {
        const auto filesBefore = folder.getNumberOfChildFiles (juce::File::findFiles);
        juce::FileOutputStream tagWriter (source);
        const cratesnip::SourceFileAccess blocked (source);
        check (tagWriter.openedOk() && ! blocked.version() && blocked.isInUseElsewhere(),
               "a program writing to the source blocks export access");
        const cratesnip::Region cut { { 0, 3 }, "Artist - Title - 01.wav", "Shared" };
        const auto locked = cratesnip::exportRegions (source, version, { cut }, folder);
        check (locked.size() == 1 && locked[0].error == cratesnip::sourceInUse,
               "export says another program is using the source instead of asking to reopen it");
        check (folder.getNumberOfChildFiles (juce::File::findFiles) == filesBefore, "a locked source produces no exports");
    }
    check (! cratesnip::SourceFileAccess (folder.getChildFile ("missing.wav")).isInUseElsewhere()
               && cratesnip::sourceAccessError (cratesnip::SourceFileAccess (folder.getChildFile ("missing.wav")))
                      == cratesnip::sourceUnavailable,
           "a missing source still asks to reopen the track");
}

void testReplacedDuringPreview (const juce::File& source, const juce::AudioBuffer<float>& fixture,
                                cratesnip::FrameRange region, const Check& check)
{
    juce::TemporaryFile previewFile (".wav");
    juce::TemporaryFile renamedPreview (".wav");
    juce::TemporaryFile replacementFile (".wav");
    const auto replacement = cratesnip::exportRegion (openWav (source), { 0, 1 },
                                                      replacementFile.getFile());
    const auto copied = source.copyFileTo (previewFile.getFile());
    const auto previewVersion = cratesnip::SourceFileAccess (previewFile.getFile()).version();
    check (replacement.error.isEmpty() && copied && previewVersion.has_value(),
           "prepare original and shorter replacement preview fixtures");
    if (replacement.error.isEmpty() && copied && previewVersion)
    {
        bool replacedDuringOpen = false;
        juce::AudioFormatManager formats;
        formats.registerFormat (new ReplaceOnDecoderOpen ([&]
        {
            replacedDuringOpen = previewFile.getFile().moveFileTo (renamedPreview.getFile())
                              && replacement.file.moveFileTo (previewFile.getFile());
        }), true);

        const auto original = cratesnip::openVerifiedPreview (formats, previewFile.getFile(),
                                                              previewVersion, region, false);
        check (replacedDuringOpen, "replace the path after preview validation and before decoder reads");
        check (original.source != nullptr && original.source->getTotalLength() == region.getLength(),
               "preview decodes the checked handle instead of reopening the replaced path");
        if (original.source != nullptr)
        {
            juce::AudioBuffer<float> originalAudio (2, 5);
            original.source->getNextAudioBlock ({ &originalAudio, 0, 5 });
            check (near (originalAudio.getSample (0, 0), fixture.getSample (0, 2)),
                   "the preview contains audio from the original file");
        }

        const auto stale = cratesnip::openVerifiedPreview (formats, previewFile.getFile(),
                                                           previewVersion, region, false);
        check (stale.source == nullptr && stale.error == cratesnip::sourceUnavailable,
               "starting another preview detects the replacement");
    }
}

void testRegionFilenames (const Check& check)
{
    check (cratesnip::withoutWavExtension ("slice.WAV ") == "slice", "a pasted WAV extension is optional");
    check (cratesnip::withoutWavExtension ("mix.wav.v2") == "mix.wav.v2", "keep dots and internal extension text");
    const cratesnip::Region named { { 1, 2 }, "Artist - Title - 02.wav", "slice" };
    check (cratesnip::regionFilename (named) == "slice.wav", "the editable name exports with a WAV extension");
    const cratesnip::Region fallback { { 1, 2 }, "Artist - Title - 02.wav", " .wav " };
    check (cratesnip::regionFilename (fallback) == fallback.suggestedFilename, "empty edited name uses its suggestion");
    const auto japanese = juce::String::fromUTF8 ("\xe9\x9f\xb3\xe6\xa5\xbd");
    const auto controls = juce::String::fromUTF8 ("\t\r\n\x01\x7f\xc2\x85");
    const auto paste = japanese + controls + "cut.wa\tv";
    check (cratesnip::stripFilenameControls (paste) == japanese + "cut.wav",
           "strip pasted control characters without changing Japanese text");
    const cratesnip::Region pasted { { 1, 2 }, "Artist - Title - 02.wav", paste };
    check (cratesnip::regionFilename (pasted) == japanese + "cut.wav",
           "export strips controls before removing a pasted extension");
    const cratesnip::Region onlyControls { { 1, 2 }, "Artist - Title - 02.wav", controls };
    check (cratesnip::regionFilename (onlyControls) == onlyControls.suggestedFilename,
           "a name containing only controls uses its suggestion");
    const cratesnip::Region reserved { { 1, 2 }, "Artist - Title - 02.wav", "CON.wav" };
    check (cratesnip::regionFilename (reserved) == "_CON.wav", "reserved device name becomes a filename");
    const cratesnip::Region legalSymbols { { 1, 2 }, "Artist - Title - 02.wav", "F#m stab, take@2; ^1" };
    check (cratesnip::regionFilename (legalSymbols) == "F#m stab, take@2; ^1.wav",
           "keep characters that Windows allows in filenames");
    const cratesnip::Region illegalSymbols { { 1, 2 }, "Artist - Title - 02.wav", R"(a<b>c:d"e/f\g|h?i*j)" };
    check (cratesnip::regionFilename (illegalSymbols) == "abcdefghij.wav", "remove characters that Windows forbids");
    const cratesnip::Region longName { { 1, 2 }, "Artist - Title - 02.wav", juce::String::repeatedString ("a", 200) };
    check (cratesnip::regionFilename (longName) == juce::String::repeatedString ("a", 128) + ".wav",
           "long names keep a 128-character stem");
}
} // namespace

int runRegionAudioTests()
{
    int failures = 0;
    const auto check = [&] (bool ok, const char* description)
    {
        if (! ok)
        {
            ++failures;
            std::cout << "FAIL: " << description << "\n";
        }
    };

    const juce::TemporaryFile source (".wav");
    juce::AudioBuffer<float> fixture (2, 12);
    if (! writeFixture (source.getFile(), fixture, check))
        return failures;

    const cratesnip::FrameRange region { 2, 7 };
    testChannelLimits (source.getFile(), region, check);
    testFormatRules (source.getFile(), check);
    testOpenErrors (source.getFile(), check);
    region_tests::testRegionPreview (source.getFile(), fixture, region, check);
    testRegionFilenames (check);

    juce::TemporaryFile batchDestination (".batch");
    const auto folder = batchDestination.getFile();
    if (folder.createDirectory().failed())
    {
        check (false, "create batch export folder");
        return failures;
    }

    region_tests::testExportPaths (source.getFile(), region, folder, check);
    region_tests::testDamagedAudio (folder, check);
    region_tests::testAudioErrors (folder, check);

    const auto version = cratesnip::SourceFileAccess (source.getFile()).version();
    check (version.has_value(), "capture the open track version");
    if (version)
    {
        testSourceSharing (source.getFile(), *version, region, folder, check);
        testReplacedDuringPreview (source.getFile(), fixture, region, check);
        region_tests::testBatchExport (source.getFile(), *version, folder, check);
    }

    folder.deleteFile();
    return failures;
}
