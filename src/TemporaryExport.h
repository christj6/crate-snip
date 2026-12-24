#pragma once

#include <juce_core/juce_core.h>

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

namespace cratesnip
{

/** Whether ordinary Win32 calls would refuse the path as too long. */
bool exceedsWindowsPathLimit (const juce::String& path);

/** An unfinished export in the destination folder. Windows deletes it when it closes, unless it was published. */
class TemporaryExport
{
public:
    explicit TemporaryExport (const juce::File& folder, bool inspectWavHeader);
    ~TemporaryExport();

    TemporaryExport (const TemporaryExport&) = delete;
    TemporaryExport& operator= (const TemporaryExport&) = delete;

    bool isOpen() const { return handle != INVALID_HANDLE_VALUE; }
    DWORD getOpenError() const { return openError; }

    class Stream final : public juce::OutputStream
    {
    public:
        explicit Stream (TemporaryExport& file) : destination (file) {}

        bool write (const void* data, size_t bytes) override;
        void flush() override { destination.flush(); }
        juce::int64 getPosition() override { return position; }
        bool setPosition (juce::int64 newPosition) override;

    private:
        TemporaryExport& destination;
        juce::int64 position = 0;
    };

    bool clearWavSpeakerMask (juce::uint32 expectedMask);
    bool flush();
    DWORD publish (const juce::File& target);

private:
    bool setDeletePending (bool deleteOnClose);

    HANDLE handle = INVALID_HANDLE_VALUE;
    DWORD openError = ERROR_SUCCESS;
    bool deletePending = false;
    bool failed = false;
    bool published = false;
};

} // namespace cratesnip
