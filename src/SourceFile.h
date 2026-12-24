#pragma once

#include <juce_core/juce_core.h>

#include <memory>
#include <optional>

namespace cratesnip
{

struct SourceVersion
{
    juce::uint64 volume;
    juce::uint64 fileIndex;
    juce::uint64 bytes;
    juce::uint64 lastWrite;
    juce::int64 changeTime;

    bool operator== (const SourceVersion&) const = default;
};

// Opens the source to read its version or to decode from the same handle. Preview allows
// tag edits, renames, and deletes. Export holds the source steady until it completes.
class SourceFileAccess final : public juce::InputStream
{
public:
    enum class Sharing { blockWriters, allowWriters };

    explicit SourceFileAccess (const juce::File&, Sharing = Sharing::blockWriters);
    std::optional<SourceVersion> version() const;

    /** True when the source couldn't be opened because another program has it open, such as a tag editor. */
    bool isInUseElsewhere() const;

    juce::int64 getTotalLength() override;
    juce::int64 getPosition() override;
    bool setPosition (juce::int64) override;
    bool isExhausted() override;
    int read (void*, int) override;

private:
    struct CloseHandle
    {
        void operator() (void*) const noexcept;
    };
    std::unique_ptr<void, CloseHandle> handle;
    juce::uint32 openError = 0;
    juce::int64 position = 0;
};

inline constexpr auto sourceUnavailable = "The source changed or is unavailable. Reopen the track in CrateSnip.";
inline constexpr auto sourceInUse = "Another program is using the source file, such as a tag editor. Close it and try again.";

/** sourceInUse when another program holds the source open, otherwise sourceUnavailable. */
juce::String sourceAccessError (const SourceFileAccess&);

} // namespace cratesnip
