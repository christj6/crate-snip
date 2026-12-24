#include "Gapless.h"
#include "RegionAudio.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <iostream>

namespace
{

#if JUCE_USE_MP3AUDIOFORMAT
// Decodes the playable audio from frame zero, so the reference never depends on a seek.
bool writeContinuousDecode (const juce::File& mp3, const juce::File& wavFile, juce::int64 frames)
{
    auto metadata = mp3.createInputStream();
    auto input = mp3.createInputStream();
    if (metadata == nullptr || input == nullptr)
        return false;

    const auto gapless = cratesnip::readGaplessInfo (*metadata, mp3);
    juce::MP3AudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> raw (format.createReaderFor (input.release(), true));
    if (raw == nullptr)
        return false;

    std::unique_ptr<juce::OutputStream> stream = wavFile.createOutputStream();
    juce::WavAudioFormat wav;
    const auto channels = static_cast<int> (raw->numChannels);
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions().withSampleRate (raw->sampleRate)
                                                                              .withNumChannels (channels)
                                                                              .withBitsPerSample (24));
    if (writer == nullptr)
        return false;

    constexpr int blockFrames = 4096;
    const auto skip = gapless ? gapless->skipFrames : 0;
    juce::AudioBuffer<float> block (channels, blockFrames);
    for (juce::int64 position = 0; position < skip + frames;)
    {
        const auto count = static_cast<int> (juce::jmin (juce::int64 { blockFrames }, skip + frames - position));
        const auto first = static_cast<int> (juce::jlimit (juce::int64 { 0 }, juce::int64 { count }, skip - position));
        if (! raw->read (block.getArrayOfWritePointers(), channels, position, count)
            || (first < count && ! writer->writeFromAudioSampleBuffer (block, first, count - first)))
            return false;
        position += count;
    }
    return true;
}
#endif

// Draws the way the editor does and returns the first column that reaches past half scale, or -1.
class DrawnTrack
{
public:
    DrawnTrack (juce::AudioFormatManager& formats, std::unique_ptr<juce::AudioFormatReader> reader)
        : rate (reader->sampleRate), thumbnail (512, formats, cache)
    {
        thumbnail.setReader (reader.release(), 0);
    }

    bool waitUntilLoaded() const
    {
        for (int i = 0; i < 1000 && ! thumbnail.isFullyLoaded(); ++i)
            juce::Thread::sleep (10);
        return thumbnail.isFullyLoaded();
    }

    int firstLoudColumn (juce::int64 firstFrame)
    {
        constexpr int width = 800, height = 200, framesPerPixel = 16;
        juce::Image image (juce::Image::ARGB, width, height, true, juce::SoftwareImageType());
        {
            juce::Graphics graphics (image);
            graphics.setColour (juce::Colours::white);
            const auto start = static_cast<double> (firstFrame) / rate;
            thumbnail.drawChannel (graphics, image.getBounds(), start, start + width * framesPerPixel / rate, 0, 1.0f);
        }

        const juce::Image::BitmapData pixels (image, juce::Image::BitmapData::readOnly);
        for (int x = 0; x < width; ++x)
            if (pixels.getPixelColour (x, height / 4).getAlpha() > 127
                || pixels.getPixelColour (x, height * 3 / 4).getAlpha() > 127)
                return x;
        return -1;
    }

private:
    const double rate;
    juce::AudioThumbnailCache cache { 1 };
    juce::AudioThumbnail thumbnail;
};

} // namespace

// Compares the zoomed-in waveform of an MP3 with a WAV of its continuous decode. The fixture needs an
// attack two seconds in. Scrolling by one frame must not move the attack.
int probeWaveformAlignment (const juce::String& mp3Path)
{
   #if JUCE_USE_MP3AUDIOFORMAT
    const juce::ScopedJuceInitialiser_GUI gui;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (mp3Path);
    juce::TemporaryFile referenceFile (".wav");
    auto reader = cratesnip::openAudioReader (formats, file);
    if (reader == nullptr || ! writeContinuousDecode (file, referenceFile.getFile(), reader->lengthInSamples))
    {
        std::cerr << "Could not decode the MP3 fixture.\n";
        return 1;
    }

    std::unique_ptr<juce::AudioFormatReader> reference (formats.createReaderFor (referenceFile.getFile()));
    if (reference == nullptr)
    {
        std::cerr << "Could not reopen the continuous decode.\n";
        return 1;
    }

    const auto attack = static_cast<juce::int64> (2 * reader->sampleRate);
    DrawnTrack mp3 (formats, std::move (reader)), wav (formats, std::move (reference));
    if (! mp3.waitUntilLoaded() || ! wav.waitUntilLoaded())
    {
        std::cerr << "The waveforms did not finish loading.\n";
        return 1;
    }

    bool aligned = true;
    for (const auto start : { attack - 1754, attack - 1753, attack - 1752 })
    {
        const auto expected = wav.firstLoudColumn (start);
        const auto drawn = mp3.firstLoudColumn (start);
        std::cout << "View from frame " << start << ": MP3 column " << drawn << ", WAV column " << expected << '\n';
        aligned = aligned && expected >= 0 && std::abs (drawn - expected) <= 1;
    }
    return aligned ? 0 : 1;
   #else
    juce::ignoreUnused (mp3Path);
    std::cerr << "The MP3 decoder is unavailable.\n";
    return 1;
   #endif
}
