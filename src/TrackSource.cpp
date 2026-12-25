#include "TrackSource.h"

namespace cratesnip
{

std::unique_ptr<juce::AudioFormatReader> TrackSource::createReader (juce::AudioFormat& format)
{
    std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (stream.get(), false));
    if (reader != nullptr)
        stream.release(); // Owned by the reader.
    return reader;
}

} // namespace cratesnip
