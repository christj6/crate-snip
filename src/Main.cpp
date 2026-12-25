#include "PcmCache.h"
#include "EditorComponent.h"
#include "ErrorLog.h"
#include "LaunchRequest.h"

#include <juce_gui_basics/juce_gui_basics.h>

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

namespace cratesnip
{
namespace
{

constexpr int minimumEditorWidth = 700;
constexpr int minimumEditorHeight = 420;

juce::Rectangle<int> openingWorkArea (const LaunchRequest& request)
{
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    const auto* display = displays.getDisplayForPoint (juce::Desktop::getInstance().getMainMouseSource().getScreenPosition());

    // The playback endpoint is message-only. Use the launching instance's visible window
    // while it still has focus, and otherwise use the display under the pointer.
    if (request.foobarTarget)
    {
        const auto foreground = GetForegroundWindow();
        DWORD processId = 0;
        if (foreground != nullptr && GetWindowThreadProcessId (foreground, &processId) != 0
            && processId == request.foobarTarget->processId)
        {
            MONITORINFO monitor {};
            monitor.cbSize = sizeof (monitor);
            if (GetMonitorInfoW (MonitorFromWindow (foreground, MONITOR_DEFAULTTONEAREST), &monitor))
            {
                const auto centre = juce::Point<float> { static_cast<float> (monitor.rcMonitor.left + monitor.rcMonitor.right) / 2.0f,
                                                        static_cast<float> (monitor.rcMonitor.top + monitor.rcMonitor.bottom) / 2.0f };
                if (const auto* foobarDisplay = displays.getDisplayForPoint (centre, true))
                    display = foobarDisplay;
            }
        }
    }

    return display != nullptr ? display->userBounds.getLargestIntegerWithin() : juce::Rectangle<int>();
}

struct EditorPanel final : juce::Component
{
    explicit EditorPanel (LaunchRequest request) : editor (std::move (request))
    {
        addAndMakeVisible (editor);
        setSize (editor.getWidth(), editor.getHeight());
    }

    void resized() override
    {
        if (getLocalBounds().isEmpty())
            return;

        // Keep the regular layout and font sizes until its minimum size can't fit.
        const auto scale = juce::jmin (1.0f, static_cast<float> (getWidth()) / minimumEditorWidth,
                                            static_cast<float> (getHeight()) / minimumEditorHeight);
        editor.setSize (juce::roundToInt (static_cast<float> (getWidth()) / scale),
                        juce::roundToInt (static_cast<float> (getHeight()) / scale));
        editor.setTransform (juce::AffineTransform::scale (scale));
    }

    EditorComponent editor;
};

} // namespace

class MainWindow final : public juce::DocumentWindow
{
public:
    MainWindow (LaunchRequest request, juce::Rectangle<int> workArea)
        : DocumentWindow (JUCE_APPLICATION_NAME_STRING,
                          juce::Desktop::getInstance().getDefaultLookAndFeel().findColour (backgroundColourId),
                          allButtons, false)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (new EditorPanel (std::move (request)), true);
        setResizable (true, true);
        fitBeforeShowing (workArea);
    }

    void open()
    {
        setVisible (true);
        editor().startLoading();
    }

    void closeButtonPressed() override
    {
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }

    void requestClose()
    {
        editor().requestClose (
            [this]
            {
                setVisible (false);
                juce::JUCEApplicationBase::quit();
            });
    }

private:
    EditorComponent& editor() { return static_cast<EditorPanel*> (getContentComponent())->editor; }

    void fitBeforeShowing (juce::Rectangle<int> workArea)
    {
        const auto preferred = getLocalBounds();
        const auto fit = [preferred] (juce::Rectangle<int> available)
        {
            return available.withSizeKeepingCentre (juce::jmin (preferred.getWidth(), available.getWidth()),
                                                     juce::jmin (preferred.getHeight(), available.getHeight()));
        };

        if (! workArea.isEmpty())
            setBounds (fit (workArea));
        addToDesktop();

        // Measure the hidden native frame after placing the peer on the destination display.
        if (auto* peer = getPeer())
            if (const auto frame = peer->getFrameSizeIfPresent())
                workArea = frame->subtractedFrom (workArea).reduced (1); // Allow for fractional-DPI rounding.

        if (! workArea.isEmpty())
            setBounds (fit (workArea));

        setResizeLimits (juce::jmin (minimumEditorWidth, getWidth()),
                         juce::jmin (minimumEditorHeight, getHeight()), 4096, 2160);
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainWindow)
};

class CrateSnipApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return JUCE_APPLICATION_NAME_STRING; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }

    // Each right-click opens its own window, so several tracks can be cut at once.
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const juce::String&) override
    {
        errorLog = createErrorLog (getApplicationVersion());
        juce::Logger::setCurrentLogger (errorLog.get());
        auto request = LaunchRequest::parse (getCommandLineParameterArray());
        const auto workArea = openingWorkArea (request);
        deleteLeftoverPcmCaches();
        mainWindow = std::make_unique<MainWindow> (std::move (request), workArea);
        mainWindow->open();
    }

    void systemRequestedQuit() override
    {
        if (mainWindow != nullptr)
            mainWindow->requestClose();
        else
            quit();
    }

    void shutdown() override
    {
        mainWindow = nullptr;
        juce::Logger::setCurrentLogger (nullptr);
        errorLog = nullptr;
    }

private:
    std::unique_ptr<juce::Logger> errorLog;
    std::unique_ptr<MainWindow> mainWindow;
};

} // namespace cratesnip

START_JUCE_APPLICATION (cratesnip::CrateSnipApplication)
