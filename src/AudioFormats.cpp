#include "AudioFormats.h"

namespace cratesnip
{

bool hasMp3Extension (const juce::File& file)
{
    return file.hasFileExtension ("mp3");
}

bool hasMp4Extension (const juce::File& file)
{
    return file.hasFileExtension ("m4a;mp4");
}

bool hasAacCandidateExtension (const juce::File& file)
{
    return file.hasFileExtension ("aac;adts") || hasMp4Extension (file);
}

bool isWavReader (const juce::AudioFormatReader& reader)
{
    return reader.getFormatName() == juce::WavAudioFormat().getFormatName();
}

bool isAiffReader (const juce::AudioFormatReader& reader)
{
    return reader.getFormatName() == juce::AiffAudioFormat().getFormatName();
}

bool isFlacReader ([[maybe_unused]] const juce::AudioFormatReader& reader)
{
   #if JUCE_USE_FLAC
    return reader.getFormatName() == juce::FlacAudioFormat().getFormatName();
   #else
    return false;
   #endif
}

} // namespace cratesnip
