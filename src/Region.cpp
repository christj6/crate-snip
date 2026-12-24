#include "Region.h"

namespace cratesnip
{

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
