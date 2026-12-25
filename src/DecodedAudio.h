#pragma once

#include <juce_core/juce_core.h>

#include <mutex>

namespace cratesnip
{

/** Where temporary decoded PCM is kept while a window is open. */
juce::File pcmCacheFolder();

/** Deletes leftover PCM caches with CrateSnip's generated filename format after a power loss or
    system crash. Windows protects caches that another window has open. Returns how many were deleted.
*/
int deleteLeftoverPcmCaches (const juce::File& folder = pcmCacheFolder());

/** Explains a Windows error from creating or writing a PCM cache. */
juce::String pcmCacheError (juce::uint32 windowsError);

struct PcmFormat
{
    juce::uint32 rate = 0;
    juce::uint32 channels = 0;
    juce::uint32 channelMask = 0;

    bool operator== (const PcmFormat&) const = default;
};

// A decoder appends interleaved float samples, then hands the completed cache to readers.
class DecodedAudio
{
public:
    DecodedAudio();
    ~DecodedAudio();

    DecodedAudio (const DecodedAudio&) = delete;
    DecodedAudio& operator= (const DecodedAudio&) = delete;

    bool isOpen() const;
    bool append (const void* data, juce::uint32 bytes);

    /** Why the temporary file couldn't be created or written. Empty if nothing has failed. */
    juce::String getWriteError() const;

    bool read (juce::int64 byteOffset, void* data, juce::uint32 bytes) const;

    PcmFormat format;
    juce::int64 frames = 0;

private:
    void* handle = nullptr;
    juce::uint32 writeError = 0;
    mutable std::mutex mutex;
};

} // namespace cratesnip
