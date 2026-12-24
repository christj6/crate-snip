#include "StereoDownmix.h"

#include <algorithm>

namespace cratesnip
{
namespace
{

constexpr float minus3dB = 0.70710678f;

// Default WAVEFORMATEXTENSIBLE masks, which are also FLAC's default channel assignments.
juce::AudioChannelSet standardLayout (int numChannels)
{
    constexpr std::array masks { 0x7, 0x33, 0x37, 0x3f, 0x70f, 0x63f };
    if (numChannels < 3 || numChannels > 8)
        return juce::AudioChannelSet::discreteChannels (numChannels);
    return juce::AudioChannelSet::fromWaveChannelMask (masks[static_cast<size_t> (numChannels - 3)]);
}

std::array<float, 2> gainsFor (juce::AudioChannelSet::ChannelType type)
{
    using T = juce::AudioChannelSet;
    const auto isOneOf = [type] (std::initializer_list<T::ChannelType> types)
    {
        return std::find (types.begin(), types.end(), type) != types.end();
    };

    if (isOneOf ({ T::left, T::wideLeft }))
        return { 1.0f, 0.0f };
    if (isOneOf ({ T::right, T::wideRight }))
        return { 0.0f, 1.0f };
    if (isOneOf ({ T::centre, T::centreSurround, T::topMiddle, T::topFrontCentre, T::topRearCentre }))
        return { minus3dB, minus3dB };
    if (isOneOf ({ T::LFE, T::LFE2 }))
        return { 0.0f, 0.0f };
    if (isOneOf ({ T::leftCentre, T::leftSurround, T::leftSurroundSide, T::leftSurroundRear,
                   T::topFrontLeft, T::topRearLeft, T::topSideLeft }))
        return { minus3dB, 0.0f };
    if (isOneOf ({ T::rightCentre, T::rightSurround, T::rightSurroundSide, T::rightSurroundRear,
                   T::topFrontRight, T::topRearRight, T::topSideRight }))
        return { 0.0f, minus3dB };
    return { 0.5f, 0.5f }; // Unrecognized positions contribute equally to both sides.
}

class StereoDownmixReader final : public juce::AudioFormatReader
{
public:
    StereoDownmixReader (std::unique_ptr<juce::AudioFormatReader> reader, std::vector<std::array<float, 2>> channelGains)
        : AudioFormatReader (nullptr, reader->getFormatName()), source (std::move (reader)), gains (std::move (channelGains))
    {
        sampleRate = source->sampleRate;
        lengthInSamples = source->lengthInSamples;
        numChannels = 2;
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples (int* const* destination, int destinationChannels, int offset,
                      juce::int64 start, int count) override
    {
        clearSamplesBeyondAvailableLength (destination, destinationChannels, offset, start, count, lengthInSamples);
        if (count <= 0)
            return true;

        const auto channels = static_cast<int> (source->numChannels);
        if (scratch.getNumChannels() != channels || scratch.getNumSamples() < count)
            scratch.setSize (channels, count, false, false, true);
        if (! source->read (&scratch, 0, count, start, false, false))
            return false;

        for (int output = 0; output < juce::jmin (2, destinationChannels); ++output)
        {
            auto* mixed = reinterpret_cast<float*> (destination[output]);
            if (mixed == nullptr)
                continue;

            mixed += offset;
            juce::FloatVectorOperations::clear (mixed, count);
            for (int channel = 0; channel < channels; ++channel)
                if (const auto gain = gains[static_cast<size_t> (channel)][static_cast<size_t> (output)]; ! juce::exactlyEqual (gain, 0.0f))
                    juce::FloatVectorOperations::addWithMultiply (mixed, scratch.getReadPointer (channel), gain, count);
        }
        return true;
    }

private:
    std::unique_ptr<juce::AudioFormatReader> source;
    const std::vector<std::array<float, 2>> gains;
    juce::AudioBuffer<float> scratch;
};

} // namespace

std::vector<std::array<float, 2>> stereoDownmixGains (const juce::AudioChannelSet& layout, int numChannels)
{
    const auto labelled = layout.size() == numChannels && ! layout.isDiscreteLayout();
    const auto speakers = labelled ? layout : standardLayout (numChannels);

    std::vector<std::array<float, 2>> gains (static_cast<size_t> (juce::jmax (0, numChannels)));
    for (int channel = 0; channel < numChannels; ++channel)
    {
        auto& gain = gains[static_cast<size_t> (channel)];
        if (speakers.size() == numChannels && ! speakers.isDiscreteLayout())
            gain = gainsFor (speakers.getTypeOfChannel (channel));
        else
            gain = channel == 0 ? std::array { 1.0f, 0.0f } : channel == 1 ? std::array { 0.0f, 1.0f } : std::array { 0.5f, 0.5f };
    }

    for (size_t output = 0; output < 2; ++output)
    {
        float total = 0.0f;
        for (const auto& gain : gains)
            total += gain[output];
        if (total > 1.0f)
            for (auto& gain : gains)
                gain[output] /= total;
    }
    return gains;
}

std::unique_ptr<juce::AudioFormatReader> downmixToStereo (std::unique_ptr<juce::AudioFormatReader> reader,
                                                         const juce::AudioChannelSet& layout)
{
    if (reader == nullptr || reader->numChannels <= 2)
        return reader;

    auto gains = stereoDownmixGains (layout, static_cast<int> (reader->numChannels));
    return std::make_unique<StereoDownmixReader> (std::move (reader), std::move (gains));
}

} // namespace cratesnip
