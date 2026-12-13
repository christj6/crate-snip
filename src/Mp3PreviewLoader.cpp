#include "Mp3PreviewLoader.h"

#include <utility>

namespace cratesnip
{

Mp3PreviewLoader::Mp3PreviewLoader (Completion callback) : onReady (std::move (callback))
{
}

Mp3PreviewLoader::~Mp3PreviewLoader()
{
    cancel();
    worker.removeAllJobs (true, -1);
    cancelPendingUpdate();
}

void Mp3PreviewLoader::request (const juce::File& file, const SourceVersion& version, FrameRange frames, bool looping)
{
    desired = Request { file, version, frames, looping };
    if (running == nullptr)
        startJob();
}

void Mp3PreviewLoader::cancel()
{
    desired.reset();
    if (running != nullptr)
        running->cancelled.store (true);
}

void Mp3PreviewLoader::startJob()
{
    running = std::make_shared<Job> (*desired);
    worker.addJob ([this, job = running, saved = cache]
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const auto& target = job->request;
        auto result = openVerifiedPreview (formats, target.file, target.version, target.frames, target.looping,
                                           &job->cancelled, saved);
        {
            const std::lock_guard lock (completedMutex);
            completed = std::move (result);
        }
        triggerAsyncUpdate();
    });
}

void Mp3PreviewLoader::handleAsyncUpdate()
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
    onReady (job->request.frames, job->request.looping, std::move (*result));
}

} // namespace cratesnip
