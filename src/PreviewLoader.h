#pragma once

#include "RegionPreview.h"

#include <juce_events/juce_events.h>

#include <functional>
#include <mutex>

namespace cratesnip
{

/** Deletes a preview on the loader's worker, because that can wait for a file read. */
struct DeleteOnWorker
{
    juce::ThreadPool* worker = nullptr;
    void operator() (BufferedPreview*) const;
};

/** A preview with enough audio buffered to start, or the reason it couldn't be opened. */
struct ReadyPreview
{
    std::unique_ptr<BufferedPreview, DeleteOnWorker> preview;
    juce::String error;
    std::shared_ptr<const PreviewPcmWindow> loopCache {};
};

// The caller requests previews on the message thread. The worker opens one at a time and retains a small
// PCM window for nearby MP3 loop edits. Completion runs on the message thread. Previews must be released
// before the loader is destroyed, and the read-ahead thread must be running while a request is pending.
class PreviewLoader final : private juce::AsyncUpdater
{
public:
    using Completion = std::function<void (FrameRange, ReadyPreview)>;

    PreviewLoader (juce::TimeSliceThread& readAhead, Completion);
    ~PreviewLoader() override;

    void request (const juce::File&, const std::optional<SourceVersion>&, FrameRange, bool looping);
    void cancel();
    bool isPending() const { return desired.has_value(); }

private:
    struct Request
    {
        juce::File file;
        std::optional<SourceVersion> version;
        FrameRange frames;
        bool looping;

        bool operator== (const Request&) const = default;
    };

    struct Job
    {
        explicit Job (const Request& value) : request (value) {}
        Request request;
        std::atomic_bool cancelled { false };
    };

    void startJob();
    void handleAsyncUpdate() override;

    juce::TimeSliceThread& readAhead;
    Completion onReady;
    std::optional<Request> desired;
    std::shared_ptr<Job> running;
    std::shared_ptr<const PreviewPcmWindow> cache;
    std::mutex completedMutex;
    std::optional<ReadyPreview> completed;
    juce::ThreadPool worker { 1 };
};

} // namespace cratesnip
