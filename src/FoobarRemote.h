#pragma once

#include "FoobarControl.h"

#include <juce_core/juce_core.h>

#include <optional>

namespace cratesnip
{

/** Sends playback commands to the native launcher endpoint that opened the editor. */
class FoobarRemote
{
public:
    explicit FoobarRemote (std::optional<FoobarControlTarget>);

    bool isAvailable() const;

    /** Returns an empty string when foobar2000 acknowledges the command. */
    juce::String pause();
    juce::String resume();

private:
    juce::String send (FoobarPlaybackCommand) const;
    const std::optional<FoobarControlTarget> target;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FoobarRemote)
};

} // namespace cratesnip
