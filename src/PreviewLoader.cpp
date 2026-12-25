#include "PreviewLoader.h"

#include <utility>

namespace cratesnip
{

void DeleteOnWorker::operator() (BufferedPreview* preview) const
{
    worker->addJob ([owned = std::shared_ptr<BufferedPreview> (preview)]() mutable { owned.reset(); });
}

PreviewLoader::PreviewLoader (juce::TimeSliceThread& readAheadThread, Completion callback)
    : readAhead (readAheadThread), onReady (std::move (callback))
{
}

PreviewLoader::~PreviewLoader()
{
    cancel();
    worker.removeAllJobs (true, -1);
    cancelPendingUpdate();

    // Deleting an undelivered preview adds a job.
    completed.reset();
    worker.removeAllJobs (true, -1);
}

void PreviewLoader::request (const juce::File& file, const std::optional<SourceVersion>& version, FrameRange frames, bool looping)
{
    desired = Request { file, version, frames, looping };
    if (running == nullptr)
        startJob();
}

void PreviewLoader::cancel()
{
    desired.reset();
    if (running != nullptr)
        running->cancelled.store (true);
}

void PreviewLoader::startJob()
{
    running = std::make_shared<Job> (*desired);
    worker.addJob ([this, job = running, saved = cache]
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const auto& target = job->request;
        auto opened = openVerifiedPreview (formats, target.file, target.version, target.frames, target.looping,
                                           &job->cancelled, saved);
        ReadyPreview result { {}, std::move (opened.error), std::move (opened.loopCache) };
        if (opened.source != nullptr)
        {
            result.preview = { new BufferedPreview (std::move (opened.source), readAhead), DeleteOnWorker { &worker } };
            result.preview->waitUntilReady (&job->cancelled);
        }
        {
            const std::lock_guard lock (completedMutex);
            completed = std::move (result);
        }
        triggerAsyncUpdate();
    });
}

void PreviewLoader::handleAsyncUpdate()
{
    auto result = [&]
    {
        const std::lock_guard lock (completedMutex);
        return std::exchange (completed, std::nullopt);
    }();
    auto job = std::exchange (running, {});
    if (! desired || ! result)
        return;

    if (! job->cancelled.load() && result->loopCache != nullptr)
        cache = result->loopCache;

    if (job->cancelled.load() || job->request != *desired)
    {
        startJob();
        return;
    }

    desired.reset();
    onReady (job->request.frames, std::move (*result));
}

} // namespace cratesnip
