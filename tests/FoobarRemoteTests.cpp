#include "FoobarControl.h"
#include "FoobarRemote.h"

#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#include <iostream>
#include <memory>

namespace
{
using cratesnip::FoobarControlTarget;
using cratesnip::FoobarPlaybackCommand;
using cratesnip::FoobarPlaybackRequest;
using cratesnip::FoobarRemote;

struct CloseEvent
{
    void operator() (void* handle) const noexcept { CloseHandle (handle); }
};
using Event = std::unique_ptr<void, CloseEvent>;

juce::String signalName (const juce::String& name, const char* signal)
{
    return "Local\\" + name + "-" + signal;
}

Event createSignal (const juce::String& name, const char* signal)
{
    return Event (CreateEventW (nullptr, FALSE, FALSE, signalName (name, signal).toWideCharPointer()));
}

Event openSignal (const juce::String& name, const char* signal)
{
    return Event (OpenEventW (EVENT_MODIFY_STATE, FALSE, signalName (name, signal).toWideCharPointer()));
}

struct EndpointState
{
    std::uint64_t cookie;
    Event paused, resumed;
};

LRESULT CALLBACK receivePlaybackRequest (HWND window, UINT message, WPARAM sender, LPARAM details)
{
    if (message == WM_NCCREATE)
    {
        const auto* creation = reinterpret_cast<const CREATESTRUCTW*> (details);
        SetWindowLongPtrW (window, GWLP_USERDATA, reinterpret_cast<LONG_PTR> (creation->lpCreateParams));
    }
    if (message == WM_DESTROY)
    {
        PostQuitMessage (0);
        return 0;
    }
    if (message != WM_COPYDATA)
        return DefWindowProcW (window, message, sender, details);

    const auto* endpoint = reinterpret_cast<const EndpointState*> (GetWindowLongPtrW (window, GWLP_USERDATA));
    const auto* data = reinterpret_cast<const COPYDATASTRUCT*> (details);
    if (endpoint == nullptr || data == nullptr || data->dwData != cratesnip::foobarControlMessageTag
        || data->cbData != sizeof (FoobarPlaybackRequest) || data->lpData == nullptr)
        return FALSE;

    FoobarPlaybackRequest request {};
    std::memcpy (&request, data->lpData, sizeof (request));
    if (request.cookie != endpoint->cookie)
        return FALSE;

    switch (request.command)
    {
        case FoobarPlaybackCommand::pause:  return SetEvent (endpoint->paused.get());
        case FoobarPlaybackCommand::resume: return SetEvent (endpoint->resumed.get());
    }
    return FALSE;
}

class TestEndpoint
{
public:
    ~TestEndpoint() { close(); }

    bool start (std::uint64_t cookie)
    {
        const auto name = "CrateSnipTest-" + juce::Uuid().toString();
        const auto ready = createSignal (name, "ready");
        paused = createSignal (name, "pause");
        resumed = createSignal (name, "resume");
        const auto executable = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
        if (! ready || ! paused || ! resumed
            || ! process.start (juce::StringArray { executable.getFullPathName(), "--foobar-test-endpoint", name,
                                                    juce::String (static_cast<juce::int64> (cookie)) }, 0)
            || WaitForSingleObject (ready.get(), 5000) != WAIT_OBJECT_0)
            return false;

        window = FindWindowExW (HWND_MESSAGE, nullptr, cratesnip::foobarControlWindowClass, name.toWideCharPointer());
        DWORD processId = 0;
        if (window == nullptr || GetWindowThreadProcessId (window, &processId) == 0)
            return false;

        target = { reinterpret_cast<std::uintptr_t> (window), static_cast<std::uint32_t> (processId), cookie };
        return true;
    }

    bool close()
    {
        DWORD owner = 0;
        if (window != nullptr && process.isRunning()
            && GetWindowThreadProcessId (window, &owner) != 0 && owner == target.processId)
            PostMessageW (window, WM_CLOSE, 0, 0);
        window = nullptr;
        if (! process.isRunning() || process.waitForProcessToFinish (1000))
            return true;
        return process.kill() && process.waitForProcessToFinish (1000);
    }

    bool received (FoobarPlaybackCommand command) const
    {
        const auto handle = command == FoobarPlaybackCommand::pause ? paused.get() : resumed.get();
        return WaitForSingleObject (handle, 0) == WAIT_OBJECT_0;
    }

    bool receivedNothing() const
    {
        const auto gotPause = received (FoobarPlaybackCommand::pause);
        const auto gotResume = received (FoobarPlaybackCommand::resume);
        return ! gotPause && ! gotResume;
    }

    FoobarControlTarget target {};

private:
    juce::ChildProcess process;
    Event paused, resumed;
    HWND window = nullptr;
};
} // namespace

int runFoobarTestEndpoint (const juce::String& name, std::uint64_t cookie)
{
    const auto ready = openSignal (name, "ready");
    EndpointState endpoint { cookie, openSignal (name, "pause"), openSignal (name, "resume") };
    if (! ready || ! endpoint.paused || ! endpoint.resumed)
        return 1;

    WNDCLASSW windowClass {};
    windowClass.lpfnWndProc = receivePlaybackRequest;
    windowClass.hInstance = GetModuleHandleW (nullptr);
    windowClass.lpszClassName = cratesnip::foobarControlWindowClass;
    if (RegisterClassW (&windowClass) == 0)
        return 1;

    const auto window = CreateWindowExW (0, windowClass.lpszClassName, name.toWideCharPointer(),
                                         0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, windowClass.hInstance, &endpoint);
    if (window == nullptr || ! SetEvent (ready.get()))
        return 1;

    MSG message {};
    BOOL result;
    while ((result = GetMessageW (&message, nullptr, 0, 0)) > 0)
        DispatchMessageW (&message);

    return result < 0 ? 1 : 0;
}

int runFoobarRemoteTests()
{
    int failures = 0;
    const auto check = [&] (bool ok, const char* description)
    {
        if (! ok)
        {
            ++failures;
            std::cout << "FAIL: " << description << "\n";
        }
        return ok;
    };

    const auto checkPlayback = [&] (FoobarRemote& remote, TestEndpoint& expected)
    {
        check (remote.isAvailable(), "originating foobar window is available");
        check (remote.pause().isEmpty() && expected.received (FoobarPlaybackCommand::pause)
               && ! expected.received (FoobarPlaybackCommand::resume), "Pause delivers the pause verb to the origin");
        check (remote.resume().isEmpty() && expected.received (FoobarPlaybackCommand::resume)
               && ! expected.received (FoobarPlaybackCommand::pause), "Resume delivers the resume verb to the origin");
    };

    TestEndpoint portable;
    if (! check (portable.start (12345), "start the headless portable player fixture"))
        return failures;

    FoobarRemote portableRemote (portable.target);
    checkPlayback (portableRemote, portable);

    TestEndpoint installed;
    if (! check (installed.start (67890), "start the headless installed player fixture"))
        return failures;
    check (portable.target.processId != installed.target.processId, "the two player fixtures use separate processes");

    checkPlayback (portableRemote, portable);
    check (installed.receivedNothing(), "portable playback commands leave the installed player alone");
    FoobarRemote installedRemote (installed.target);
    checkPlayback (installedRemote, installed);
    check (portable.receivedNothing(), "installed playback commands leave the portable player alone");

    FoobarRemote standalone (std::nullopt);
    check (! standalone.isAvailable() && standalone.pause().isNotEmpty() && standalone.resume().isNotEmpty(),
           "a standalone editor cannot choose a foobar window");
    check (portable.receivedNothing() && installed.receivedNothing(), "missing origin sends no playback command");

    auto wrongProcess = portable.target;
    wrongProcess.processId = installed.target.processId;
    FoobarRemote incorrectProcess (wrongProcess);
    check (! incorrectProcess.isAvailable() && incorrectProcess.pause().isNotEmpty(), "reject a mismatched player PID");
    auto wrongCookie = portable.target;
    wrongCookie.cookie = installed.target.cookie;
    FoobarRemote incorrectCookie (wrongCookie);
    check (incorrectCookie.resume().isNotEmpty(), "reject a mismatched player cookie");
    check (portable.receivedNothing() && installed.receivedNothing(), "invalid origins send no accepted playback command");

    check (portable.close(), "close the originating portable player");
    check (! portableRemote.isAvailable() && portableRemote.pause().isNotEmpty() && portableRemote.resume().isNotEmpty(),
           "do not switch players after the origin closes");
    check (installed.receivedNothing(), "a stale origin leaves the remaining player alone");
    return failures;
}
