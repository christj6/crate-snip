#pragma once

#include <cstdint>

namespace cratesnip
{

// Shared by the native launcher and editor. The endpoint belongs to a single foobar2000 process.
struct FoobarControlTarget
{
    std::uintptr_t window;
    std::uint32_t processId;
    std::uint64_t cookie;
};

enum class FoobarPlaybackCommand : std::uint64_t { pause = 1, resume = 2 };

struct FoobarPlaybackRequest
{
    std::uint64_t cookie;
    FoobarPlaybackCommand command;
};

static_assert (sizeof (FoobarPlaybackRequest) == 16);

inline constexpr wchar_t foobarControlWindowClass[] = L"CrateSnip.FoobarPlayback.v1";
inline constexpr std::uintptr_t foobarControlMessageTag = 0x43525331;

} // namespace cratesnip
