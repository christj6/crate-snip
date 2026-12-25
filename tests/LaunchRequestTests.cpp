#include "LaunchRequest.h"

#include <iostream>

namespace
{
int failures = 0;

void check (bool condition, const char* description)
{
    if (! condition)
    {
        ++failures;
        std::cout << "FAIL: " << description << "\n";
    }
}

using cratesnip::LaunchRequest;

void testFullRequest()
{
    const auto r = LaunchRequest::parse ({ "C:\\Music\\a b.flac", "--artist", "Can", "--title", "Vitamin C", "--position", "83.456000" });

    check (r.file == juce::File ("C:\\Music\\a b.flac"), "full: path");
    check (r.artist == "Can" && r.title == "Vitamin C", "full: tags");
    check (r.positionSeconds.has_value() && std::abs (*r.positionSeconds - 83.456) < 1.0e-9, "full: position");
    check (r.problems.isEmpty(), "full: no problems");
    check (r.suggestedFilename (1) == "can-vitaminC-chunk1.wav", "full: suggested filename");
}

void testFoobarTarget()
{
    const auto request = LaunchRequest::parse ({ "C:\\x.wav", "--foobar-target", "131080:1536:16234567891234567890" });
    check (request.foobarTarget && request.foobarTarget->window == 131080 && request.foobarTarget->processId == 1536
           && request.foobarTarget->cookie == 16234567891234567890ULL && request.problems.isEmpty(),
           "launcher playback target preserves the window, PID, and unsigned cookie");

    for (const char* value : { "0:1536:42", "131080:0:42", "131080:1536:0", "131080:-1:42", "131080:4294967296:42",
                              "131080:1536:18446744073709551616", "131080:1536:42x", "131080::42", "1:2:3:4" })
    {
        const auto invalid = LaunchRequest::parse ({ "C:\\x.wav", "--foobar-target", value });
        check (! invalid.foobarTarget && invalid.problems.size() == 1, "invalid launcher playback target is rejected");
    }
}

void testMissingTagsFallBackToFileName()
{
    const auto r = LaunchRequest::parse ({ "C:\\Music\\Track 07.mp3", "--artist", "?", "--title", "" });

    check (r.artist.isEmpty(), "missing: '?' artist is empty");
    check (r.suggestedFilename (3) == "track07-chunk3.wav", "missing: falls back to the source filename");
}

void testPositionThatIsNotANumber()
{
    for (const auto* text : { "?", "1:23", "-4", "1.2.3", "." })
    {
        const auto r = LaunchRequest::parse ({ "C:\\x.wav", "--position", text });
        check (! r.positionSeconds.has_value(), "bad position rejected");
        check (r.problems.size() == 1, "bad position reported");
    }

    const auto empty = LaunchRequest::parse ({ "C:\\x.wav", "--position", "" });
    check (! empty.positionSeconds.has_value() && empty.problems.isEmpty(), "empty position is silently absent");
}

void testIllegalFileNameCharacters()
{
    const auto r = LaunchRequest::parse ({ "C:\\x.wav", "--artist", "AC/DC", "--title", "What? \"Why\"" });
    check (r.suggestedFilename (1) == "acDc-whatWhy-chunk1.wav", "punctuation separates words");
}

void testCamelCaseFilenames()
{
    LaunchRequest request;
    request.artist = "The Beatles";
    request.title = "Tomorrow Never Knows";
    check (request.suggestedFilename (1) == "beatles-tomorrowNeverKnows-chunk1.wav", "Beatles example");
    check (request.suggestedFilename (2) == "beatles-tomorrowNeverKnows-chunk2.wav", "second chunk");

    request.artist = "tHE   Heavy";
    request.title = "The Big Bad Wolf";
    check (request.suggestedFilename (10) == "heavy-theBigBadWolf-chunk10.wav", "leading artist article is case-insensitive");

    request.artist = "Cage the Elephant";
    request.title = "Ain't No Rest";
    check (request.suggestedFilename (1) == "cageTheElephant-aintNoRest-chunk1.wav", "interior artist article and apostrophe");

    request.artist = "A$AP Rocky";
    request.title = "Jay-Z & P!nk";
    check (request.suggestedFilename (1) == "aapRocky-jayZPnk-chunk1.wav", "symbols inside words are dropped, separators split");

    request.artist = juce::String::fromUTF8 ("Beyonc\xc3\xa9");
    request.title = juce::String::fromUTF8 ("D\xc3\x89" "J\xc3\x80 VU");
    check (request.suggestedFilename (1) == juce::String::fromUTF8 ("beyonc\xc3\xa9-d\xc3\xa9" "j\xc3\xa0Vu-chunk1.wav"),
           "Unicode tags and casing");

    request.artist = juce::String::repeatedString ("Artist ", 40);
    request.title = "Song Name";
    const auto longName = request.suggestedFilename (100);
    check (longName.length() <= 132 && longName.endsWith ("-songName-chunk100.wav"), "long names preserve both tags and chunk suffix");
}

void testOddArguments()
{
    const auto r = LaunchRequest::parse ({ "relative.wav", "C:\\a.wav", "C:\\b.wav", "--bogus", "--title" });

    check (r.file == juce::File ("C:\\a.wav"), "odd: first full path wins");
    check (r.problems.size() == 4, "odd: relative path, extra path, unknown option and missing value reported");
}
} // namespace

int runRegionAudioTests();
int runWaveformViewTests();
int runPcmCacheTests();
int runPreviewLoaderTests();
int runErrorLogTests();
int runErrorLogWriter (const juce::String& path, const juce::String& writer);
int runGaplessTests();
int runEditorComponentTests();
int runFoobarRemoteTests();
int runFoobarTestEndpoint (const juce::String& name, std::uint64_t cookie);

int probeAudioFormats (const juce::StringArray& files, const juce::String& referencePath = {});
int probeOnsets (const juce::StringArray& files);
int probeMp3Timing (const juce::String& mp3Path, const juce::String& referencePath);
int probeMp3PreviewAccuracy (const juce::String& mp3Path, bool nearEnd);
int probeWaveformAlignment (const juce::String& mp3Path);
int benchmarkMp3Batch (const juce::String& mp3Path, const juce::String& outputPath, int iterations);
int benchmarkMp3Loops (const juce::String& mp3Path, int iterations);

int wmain (int argc, wchar_t* argv[])
{
    const auto command = argc > 1 ? juce::String (argv[1]) : juce::String();
    if (command == "--foobar-test-endpoint")
        return argc == 4 ? runFoobarTestEndpoint (argv[2], static_cast<std::uint64_t> (juce::String (argv[3]).getLargeIntValue())) : 1;

    if (command == "--write-error-log")
        return argc == 4 ? runErrorLogWriter (argv[2], argv[3]) : 1;

    if (command == "--probe-mp3-preview-accuracy")
    {
        const auto nearEnd = argc == 4 && juce::String (argv[3]) == "--near-end";
        if (argc != 3 && ! nearEnd)
        {
            std::cerr << "Specify an MP3 fixture with an optional --near-end flag.\n";
            return 1;
        }
        return probeMp3PreviewAccuracy (argv[2], nearEnd);
    }

    if (command == "--probe-waveform-alignment")
    {
        if (argc != 3)
        {
            std::cerr << "Specify an MP3 fixture with an attack at two seconds.\n";
            return 1;
        }
        return probeWaveformAlignment (argv[2]);
    }

    if (command == "--benchmark-mp3-loops")
    {
        if (argc != 4)
        {
            std::cerr << "Specify an MP3 and an iteration count.\n";
            return 1;
        }
        return benchmarkMp3Loops (argv[2], juce::String (argv[3]).getIntValue());
    }

    if (command == "--benchmark-mp3-batch")
    {
        if (argc != 5)
        {
            std::cerr << "Specify an MP3, an existing scratch folder, and an iteration count.\n";
            return 1;
        }
        return benchmarkMp3Batch (argv[2], argv[3], juce::String (argv[4]).getIntValue());
    }

    if (command == "--probe-format-reference" || command == "--probe-mp3-timing")
    {
        if (argc != 4)
        {
            std::cerr << "Specify an audio file and a reference WAV.\n";
            return 1;
        }
        if (command == "--probe-mp3-timing")
            return probeMp3Timing (juce::String (argv[2]), juce::String (argv[3]));
        return probeAudioFormats ({ juce::String (argv[2]) }, juce::String (argv[3]));
    }

    if (command == "--probe-formats" || command == "--probe-onsets")
    {
        juce::StringArray paths;
        for (int i = 2; i < argc; ++i)
            paths.add (juce::String (argv[i]));
        return command == "--probe-formats" ? probeAudioFormats (paths) : probeOnsets (paths);
    }

    testFullRequest();
    testFoobarTarget();
    testMissingTagsFallBackToFileName();
    testPositionThatIsNotANumber();
    testIllegalFileNameCharacters();
    testCamelCaseFilenames();
    testOddArguments();
    failures += runRegionAudioTests();
    failures += runWaveformViewTests();
    failures += runPcmCacheTests();
    failures += runPreviewLoaderTests();
    failures += runErrorLogTests();
    failures += runGaplessTests();
    failures += runEditorComponentTests();
    failures += runFoobarRemoteTests();

    std::cout << (failures == 0 ? "All CrateSnip tests passed\n" : "CrateSnip tests FAILED\n");
    return failures == 0 ? 0 : 1;
}
