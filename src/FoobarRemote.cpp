#include "FoobarRemote.h"

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

#include <iterator>
#include <string_view>

namespace cratesnip
{

FoobarRemote::FoobarRemote (std::optional<FoobarControlTarget> origin)
    : target (origin)
{
}

bool FoobarRemote::isAvailable() const
{
    if (! target)
        return false;

    const auto window = reinterpret_cast<HWND> (target->window);
    DWORD processId = 0;
    if (window == nullptr || window == HWND_BROADCAST
        || GetWindowThreadProcessId (window, &processId) == 0 || processId != target->processId)
        return false;

    wchar_t windowClass[64] {};
    const auto length = GetClassNameW (window, windowClass, static_cast<int> (std::size (windowClass)));
    return std::wstring_view (windowClass, static_cast<size_t> (length)) == foobarControlWindowClass;
}

juce::String FoobarRemote::pause()  { return send (FoobarPlaybackCommand::pause); }
juce::String FoobarRemote::resume() { return send (FoobarPlaybackCommand::resume); }

juce::String FoobarRemote::send (FoobarPlaybackCommand command) const
{
    if (! isAvailable())
        return "The foobar2000 instance that opened this editor is unavailable. Reopen the track from foobar2000.";

    FoobarPlaybackRequest request { target->cookie, command };
    COPYDATASTRUCT message { foobarControlMessageTag, sizeof (request), &request };
    DWORD_PTR acknowledged = FALSE;
    if (SendMessageTimeoutW (reinterpret_cast<HWND> (target->window), WM_COPYDATA, 0,
                             reinterpret_cast<LPARAM> (&message), SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT,
                             500, &acknowledged) == 0 || acknowledged != TRUE)
        return "The foobar2000 instance did not acknowledge the playback command.";

    return {};
}

} // namespace cratesnip
