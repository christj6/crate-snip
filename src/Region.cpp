#include "Region.h"

#include <cmath>

namespace cratesnip
{

FrameRange padSpan (FrameRange span, juce::int64 length, juce::int64 padding)
{
    return { span.getStart() - juce::jmin (padding, span.getStart()),
             span.getEnd() + juce::jmin (padding, length - span.getEnd()) };
}

juce::String formatTime (double seconds)
{
    const auto milliseconds = static_cast<juce::int64> (std::llround (seconds * 1000.0));
    return juce::String (milliseconds / 60000) + ":"
           + juce::String (milliseconds / 1000 % 60).paddedLeft ('0', 2) + "."
           + juce::String (milliseconds % 1000).paddedLeft ('0', 3);
}

juce::String rangeText (FrameRange range, double sampleRate)
{
    return formatTime (static_cast<double> (range.getStart()) / sampleRate)
           + " to " + formatTime (static_cast<double> (range.getEnd()) / sampleRate);
}

juce::String stripFilenameControls (const juce::String& name)
{
    static const auto controls = []
    {
        juce::String characters;
        for (juce::juce_wchar character = 1; character < 0x20; ++character)
            characters += character;
        for (juce::juce_wchar character = 0x7f; character <= 0x9f; ++character)
            characters += character;
        return characters;
    }();
    return name.removeCharacters (controls);
}

juce::String withoutWavExtension (const juce::String& name)
{
    const auto trimmed = name.trimEnd();
    return trimmed.endsWithIgnoreCase (wavExtension) ? trimmed.dropLastCharacters (4) : name;
}

juce::String regionFilename (const Region& region)
{
    // Remove only the characters Windows forbids. JUCE's createLegalFileName also drops
    // legal characters such as # (F#m), @, comma, and semicolon.
    constexpr int maxStemLength = 128;
    const auto name = withoutWavExtension (stripFilenameControls (region.name).trim());
    auto stem = name.removeCharacters (R"(<>:"/\|?*)").substring (0, maxStemLength).trim().trimCharactersAtEnd (" .");
    if (stem.isEmpty())
        return region.suggestedFilename;

    const auto deviceName = stem.upToFirstOccurrenceOf (".", false, false).trimEnd().toUpperCase();
    const auto last = deviceName.getLastCharacter();
    const auto numberedDevice = deviceName.length() == 4
                              && (deviceName.startsWith ("COM") || deviceName.startsWith ("LPT"))
                              && ((last >= '1' && last <= '9') || last == 0xb9 || last == 0xb2 || last == 0xb3);
    if (numberedDevice || deviceName == "CON" || deviceName == "PRN" || deviceName == "AUX"
        || deviceName == "NUL" || deviceName == "CONIN$" || deviceName == "CONOUT$")
        stem = "_" + stem;

    return stem + wavExtension;
}

} // namespace cratesnip
