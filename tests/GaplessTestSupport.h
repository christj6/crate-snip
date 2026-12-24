#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <initializer_list>

namespace gapless_tests
{
using Check = std::function<void (bool, const char*)>;

inline juce::MemoryBlock bigEndian (juce::uint64 value, int bytes)
{
    juce::MemoryBlock block (static_cast<size_t> (bytes));
    auto* data = static_cast<juce::uint8*> (block.getData());
    for (int i = bytes; i > 0; --i)
    {
        data[i - 1] = static_cast<juce::uint8> (value & 0xff);
        value >>= 8;
    }
    return block;
}

inline juce::MemoryBlock join (std::initializer_list<juce::MemoryBlock> parts)
{
    juce::MemoryBlock block;
    for (const auto& part : parts)
        block.append (part.getData(), part.getSize());
    return block;
}

inline juce::MemoryBlock text (const juce::String& value)
{
    return { value.toRawUTF8(), value.getNumBytesAsUTF8() };
}

inline juce::MemoryBlock id3v2 (juce::uint32 size, bool footer = false)
{
    return join ({ text ("ID3"), bigEndian (0x0400, 2), bigEndian (footer ? 0x10 : 0, 1),
                   bigEndian (size, 4), juce::MemoryBlock (size + (footer ? 10 : 0), true) });
}

void testMp3FrameScanning (const Check& check);

} // namespace gapless_tests
