#pragma once

#include "Region.h"
#include "SourceFile.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <functional>
#include <memory>

namespace region_tests
{
using Check = std::function<void (bool, const char*)>;

inline std::unique_ptr<juce::AudioFormatReader> openWav (const juce::File& file)
{
    juce::WavAudioFormat wav;
    auto stream = file.createInputStream();
    return stream != nullptr ? std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (stream.release(), true))
                             : nullptr;
}

inline bool near (float actual, float expected)
{
    return std::abs (actual - expected) < 0.000001f;
}

void testRegionPreview (const juce::File& source, const juce::AudioBuffer<float>& fixture,
                        cratesnip::FrameRange region, const Check& check);
void testDamagedAudio (const juce::File& folder, const Check& check);
void testAudioErrors (const juce::File& folder, const Check& check);
void testExportPaths (const juce::File& source, cratesnip::FrameRange region,
                      const juce::File& folder, const Check& check);
void testBatchExport (const juce::File& source, const cratesnip::SourceVersion& version,
                      const juce::File& folder, const Check& check);
} // namespace region_tests
