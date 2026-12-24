#include "SurroundChannels.h"

#include <array>

namespace cratesnip
{

namespace
{

#if JUCE_USE_OGGVORBIS || JUCE_USE_OPUS
class SurroundChannelReader final : public juce::AudioFormatReader
{
public:
    using ChannelOrder = std::array<int, 8>;

    SurroundChannelReader (std::unique_ptr<juce::AudioFormatReader> reader,
                           juce::AudioChannelSet outputLayout, ChannelOrder sourceChannels)
        : AudioFormatReader (nullptr, reader->getFormatName()), source (std::move (reader)),
          layout (std::move (outputLayout)), sourceForOutput (sourceChannels)
    {
        sampleRate = source->sampleRate;
        bitsPerSample = source->bitsPerSample;
        lengthInSamples = source->lengthInSamples;
        numChannels = source->numChannels;
        usesFloatingPointData = source->usesFloatingPointData;
        metadataValues = source->metadataValues;
    }

    juce::AudioChannelSet getChannelLayout() override { return layout; }

    bool readSamples (int* const* destination, int destinationChannels, int offset,
                      juce::int64 start, int count) override
    {
        const auto channels = static_cast<int> (numChannels);
        std::array<int*, 8> sourceDestinations {};
        for (int channel = 0; channel < juce::jmin (channels, destinationChannels); ++channel)
        {
            const auto sourceChannel = sourceForOutput[static_cast<size_t> (channel)];
            sourceDestinations[static_cast<size_t> (sourceChannel)] = destination[channel];
        }

        return source->readSamples (sourceDestinations.data(), channels, offset, start, count);
    }

private:
    std::unique_ptr<juce::AudioFormatReader> source;
    juce::AudioChannelSet layout;
    ChannelOrder sourceForOutput;
};
#endif

} // namespace

std::unique_ptr<juce::AudioFormatReader> reorderSurroundChannels ([[maybe_unused]] juce::AudioFormat& format,
                                                                 std::unique_ptr<juce::AudioFormatReader> reader)
{
   #if JUCE_USE_OGGVORBIS
    if (dynamic_cast<juce::OggVorbisAudioFormat*> (&format) != nullptr)
    {
        if (reader->numChannels == 3 || reader->numChannels == 5)
        {
            // Vorbis puts the centre before the front right. WAV and stereo preview use FL, FR first.
            constexpr SurroundChannelReader::ChannelOrder order { 0, 2, 1, 3, 4 };
            const auto layout = reader->numChannels == 3 ? juce::AudioChannelSet::createLCR()
                                                         : juce::AudioChannelSet::create5point0();
            reader = std::make_unique<SurroundChannelReader> (std::move (reader), layout, order);
        }
        else if (reader->numChannels == 6)
        {
            // Vorbis reader planes are FL, FC, FR, BL, BR, LFE.
            constexpr SurroundChannelReader::ChannelOrder order { 0, 2, 1, 5, 3, 4 };
            reader = std::make_unique<SurroundChannelReader> (std::move (reader), juce::AudioChannelSet::create5point1(), order);
        }
        else if (reader->numChannels == 7)
        {
            // Vorbis 6.1 planes are FL, FC, FR, SL, SR, BC, LFE. WAV orders FL, FR, FC, LFE, BC, SL, SR.
            constexpr SurroundChannelReader::ChannelOrder order { 0, 2, 1, 6, 5, 3, 4 };
            const auto layout = juce::AudioChannelSet::fromWaveChannelMask (0x70f);
            reader = std::make_unique<SurroundChannelReader> (std::move (reader), layout, order);
        }
        else if (reader->numChannels == 8)
        {
            // Vorbis 7.1 planes are FL, FC, FR, SL, SR, BL, BR, LFE. WAV orders FL, FR, FC, LFE, BL, BR, SL, SR.
            constexpr SurroundChannelReader::ChannelOrder order { 0, 2, 1, 7, 5, 6, 3, 4 };
            const auto layout = juce::AudioChannelSet::fromWaveChannelMask (0x63f);
            reader = std::make_unique<SurroundChannelReader> (std::move (reader), layout, order);
        }
    }
   #endif

   #if JUCE_USE_OPUS
    if (dynamic_cast<juce::OpusAudioFormat*> (&format) != nullptr)
    {
        if (reader->numChannels == 7)
        {
            // JUCE's Opus reader delivers SL/SR before BC. WAV places the back centre first.
            constexpr SurroundChannelReader::ChannelOrder order { 0, 1, 2, 3, 6, 4, 5 };
            const auto layout = juce::AudioChannelSet::fromWaveChannelMask (0x70f);
            reader = std::make_unique<SurroundChannelReader> (std::move (reader), layout, order);
        }
        else if (reader->numChannels == 8)
        {
            // JUCE's Opus reader delivers SL/SR before BL/BR. WAV places the back pair first.
            constexpr SurroundChannelReader::ChannelOrder order { 0, 1, 2, 3, 6, 7, 4, 5 };
            const auto layout = juce::AudioChannelSet::fromWaveChannelMask (0x63f);
            reader = std::make_unique<SurroundChannelReader> (std::move (reader), layout, order);
        }
    }
   #endif

    return reader;
}

} // namespace cratesnip
