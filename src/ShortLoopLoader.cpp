#include "ShortLoopLoader.h"

#include <utility>

namespace cratesnip
{

ShortLoopLoader::ShortLoopLoader (Completion callback) : onReady (std::move (callback))
{
}

ShortLoopLoader::~ShortLoopLoader()
{
    cancel();
    worker.removeAllJobs (true, -1);
    cancelPendingUpdate();
}

void ShortLoopLoader::request (const juce::File& file, const SourceVersion& version, FrameRange frames)
{
    desired = Request { file, version, frames };
    if (running == nullptr)
        startJob();
}

void ShortLoopLoader::cancel()
{
    desired.reset();
    if (running != nullptr)
        running->cancelled.store (true);
}

void ShortLoopLoader::startJob()
{
    running = std::make_shared<Job> (*desired);
    worker.addJob ([this, job = running, saved = cache]
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const auto& target = job->request;
        auto result = openVerifiedPreview (formats, target.file, target.version, target.frames, true,
                                           &job->cancelled, saved);
        {
            const std::lock_guard lock (completedMutex);
            completed = std::move (result);
        }
        triggerAsyncUpdate();
    });
}

void ShortLoopLoader::handleAsyncUpdate()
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
