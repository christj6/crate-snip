#include "AiffAudio.h"

#include <array>
#include <cstring>

namespace cratesnip
{

std::optional<juce::int64> countAiffSoundBytes (juce::InputStream& stream, const std::atomic_bool* cancelled)
{
    const auto fileEnd = stream.getTotalLength();
    const auto savedPosition = stream.getPosition();
    const juce::ScopeGuard restorePosition { [&] { stream.setPosition (savedPosition); } };

    std::array<juce::uint8, 12> form {};
    if (fileEnd < 12 || ! stream.setPosition (0) || stream.read (form.data(), 12) != 12
        || std::memcmp (form.data(), "FORM", 4) != 0
        || (std::memcmp (form.data() + 8, "AIFF", 4) != 0 && std::memcmp (form.data() + 8, "AIFC", 4) != 0))
        return {};

    const auto formEnd = 8 + static_cast<juce::int64> (juce::ByteOrder::bigEndianInt (form.data() + 4));
    const auto end = juce::jmin (formEnd, fileEnd);
    bool sawCommon = false;
    std::optional<juce::int64> soundBytes;

    for (juce::int64 position = 12; position <= end - 8;)
    {
        std::array<juce::uint8, 8> chunk {};
        if ((cancelled != nullptr && cancelled->load()) || ! stream.setPosition (position)
            || stream.read (chunk.data(), 8) != 8)
            return {};

        const auto payload = position + 8;
        const auto size = static_cast<juce::int64> (juce::ByteOrder::bigEndianInt (chunk.data() + 4));
        if (size > end - payload)
            return {};

        if (std::memcmp (chunk.data(), "COMM", 4) == 0)
        {
            if (sawCommon || size < 18 || (size > 18 && size < 22))
                return {};
            sawCommon = true;
        }
        else if (std::memcmp (chunk.data(), "FVER", 4) == 0)
        {
            std::array<juce::uint8, 4> version {};
            if (size < 4 || stream.read (version.data(), 4) != 4)
                return {};
            const auto value = juce::ByteOrder::bigEndianInt (version.data());
            if (value != 0 && value != 0xa2805140u)
                return {};
        }
        else if (std::memcmp (chunk.data(), "SSND", 4) == 0)
        {
            std::array<juce::uint8, 8> soundHeader {};
            // JUCE uses the sample format from COMM when it reaches SSND.
            if (! sawCommon || soundBytes || size < 8 || stream.read (soundHeader.data(), 8) != 8)
                return {};
            const auto offset = static_cast<juce::int64> (juce::ByteOrder::bigEndianInt (soundHeader.data()));
            if (offset > size - 8)
                return {};

            soundBytes = size - 8 - offset;
        }

        position = payload + size + (size & 1);
    }

    return soundBytes;
}

juce::String aiffDecodingError (const juce::AudioFormatReader& reader)
{
    // Match the AIFF reader's sample conversion, rather than the writer's advertised depths.
    const auto depth = reader.bitsPerSample;
    if (depth == 32 || (! reader.usesFloatingPointData && (depth == 8 || depth == 16 || depth == 24)))
        return {};

    if (reader.getFormatName() != juce::AiffAudioFormat().getFormatName())
        return {};

    return juce::String (depth) + "-bit "
           + (reader.usesFloatingPointData ? "floating-point" : "PCM")
           + " AIFF audio is unsupported.\nConvert the file to 24-bit AIFF or WAV and reopen it.";
}

juce::String checkAiffRegion (const juce::AudioFormatReader& reader, FrameRange region, const std::atomic_bool* cancelled)
{
    if (reader.input == nullptr || reader.getFormatName() != juce::AiffAudioFormat().getFormatName())
        return {};

    const auto soundBytes = countAiffSoundBytes (*reader.input, cancelled);
    const auto bytesPerFrame = static_cast<juce::int64> (reader.numChannels) * (reader.bitsPerSample / 8);
    // Check whole frames within SSND, excluding its offset bytes and any following chunks.
    if (! soundBytes || bytesPerFrame <= 0 || region.getEnd() > *soundBytes / bytesPerFrame)
        return cancelled != nullptr && cancelled->load() ? "Export cancelled." : damagedAiff;

    return {};
}

} // namespace cratesnip
