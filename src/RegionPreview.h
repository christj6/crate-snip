#pragma once

#include "RegionAudio.h"

namespace juce { class AudioTransportSource; }

namespace cratesnip
{

std::unique_ptr<juce::AudioFormatReaderSource> makePreviewSource (std::unique_ptr<juce::AudioFormatReader>,
                                                                  FrameRange, bool looping);

class BufferedPreview final : public juce::BufferingAudioSource
{
public:
    BufferedPreview (std::unique_ptr<juce::AudioFormatReaderSource>, juce::TimeSliceThread&);
    void attachTo (juce::AudioTransportSource&);
    double getSampleRate() const { return readerRate; }
    juce::int64 getTotalLength() const override;

private:
    const double readerRate;
    juce::AudioFormatReaderSource* const memoryLoop;
};

struct PreviewPcmWindow;

struct VerifiedPreview
{
    std::unique_ptr<juce::AudioFormatReaderSource> source;
    juce::String error;
    std::shared_ptr<const PreviewPcmWindow> loopCache {};
};

VerifiedPreview openVerifiedPreview (juce::AudioFormatManager&, const juce::File&,
                                     const std::optional<SourceVersion>& expectedVersion, FrameRange, bool looping,
                                     const std::atomic_bool* cancelled = nullptr,
                                     std::shared_ptr<const PreviewPcmWindow> loopCache = {});

} // namespace cratesnip
