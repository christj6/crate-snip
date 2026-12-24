#pragma once

#include "RegionExport.h"

#include <memory>

namespace cratesnip
{

/** An unfinished WAV in the destination folder. Closing it discards any unpublished file. */
class TemporaryExport
{
public:
    TemporaryExport (const juce::File& destination, juce::uint32 temporarySpeakerMask);
    ~TemporaryExport();

    TemporaryExport (const TemporaryExport&) = delete;
    TemporaryExport& operator= (const TemporaryExport&) = delete;

    std::unique_ptr<juce::OutputStream> createStream();
    juce::String getOpenError() const { return openError; }

    /** After the writer closes, clear any temporary speaker mask and save under an unused name. */
    ExportResult publish (const std::atomic_bool* cancelled);

private:
    class Stream;

    bool clearWavSpeakerMask();
    bool flush();
    juce::uint32 renameToTarget();
    bool setDeletePending (bool deleteOnClose);

    const juce::File requested;
    juce::File target;
    const juce::uint32 temporaryMask;
    void* handle = nullptr;
    juce::String openError;
    bool deletePending = false;
    bool failed = false;
    bool published = false;
};

} // namespace cratesnip
