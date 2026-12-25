#pragma once

#include "Gapless.h"
#include "SourceFile.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <memory>
#include <optional>

namespace cratesnip
{

struct AudioOpenError
{
    juce::String decoders;
    juce::String message;
};

// What happened when one decoder tried a track. An opener that returns tryNext must leave the source's stream in
// place for the next decoder. A failure stops the search, with an empty error when there's nothing specific to report.
struct OpenResult
{
    enum class Status { opened, tryNext, failed };

    static OpenResult opened (std::unique_ptr<juce::AudioFormatReader> reader) { return { Status::opened, std::move (reader), {} }; }
    static OpenResult tryNext() { return { Status::tryNext, {}, {} }; }
    static OpenResult failed (AudioOpenError reason = {}) { return { Status::failed, {}, std::move (reason) }; }

    Status status;
    std::unique_ptr<juce::AudioFormatReader> reader;
    AudioOpenError error;
};

/** An open track, and what every decoder needs to read it. */
struct TrackSource
{
    const juce::File& file;
    std::unique_ptr<SourceFileAccess> stream;
    const SourceVersion& version;
    const std::optional<GaplessInfo> gapless;
    const std::atomic_bool* cancelled;

    /** The reader takes the stream on success. Otherwise the stream stays here for the next decoder. */
    std::unique_ptr<juce::AudioFormatReader> createReader (juce::AudioFormat&);

    bool isCancelled() const { return cancelled != nullptr && cancelled->load(); }
};

} // namespace cratesnip
