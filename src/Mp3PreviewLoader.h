#pragma once

#include "RegionPreview.h"

#include <juce_events/juce_events.h>

#include <functional>
#include <mutex>

namespace cratesnip
{

// The caller requests MP3 previews on the message thread. The worker keeps one decode in
// flight and retains a small PCM window for nearby loop edits. Completion runs on the message thread.
class Mp3PreviewLoader final : private juce::AsyncUpdater
{
public:
    using Completion = std::function<void (FrameRange, bool, VerifiedPreview)>;

    explicit Mp3PreviewLoader (Completion);
    ~Mp3PreviewLoader() override;

    void request (const juce::File&, const SourceVersion&, FrameRange, bool looping);
    void cancel();
    bool isPending() const { return desired.has_value(); }

private:
    struct Request
    {
        juce::File file;
        SourceVersion version;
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

    Completion onReady;
    std::optional<Request> desired;
    std::shared_ptr<Job> running;
    std::shared_ptr<const PreviewPcmWindow> cache;
    std::mutex completedMutex;
    std::optional<VerifiedPreview> completed;
    juce::ThreadPool worker { 1 };
};

} // namespace cratesnip
