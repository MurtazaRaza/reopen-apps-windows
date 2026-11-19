#include "capture/window_filter.h"

#include <array>
#include <string_view>

namespace reopener {

namespace {

// Top-level windows that belong to the shell itself rather than to an app.
constexpr std::array<std::wstring_view, 9> kShellClasses = {
    L"Progman",
    L"WorkerW",
    L"Shell_TrayWnd",
    L"Shell_SecondaryTrayWnd",
    L"Windows.UI.Core.CoreWindow",  // real store apps surface as ApplicationFrameWindow
    L"XamlExplorerHostIslandWindow",
    L"Shell_InputSwitchTopLevelWindow",
    L"TopLevelWindowForOverflowXamlIsland",
    L"NotifyIconOverflowWindow",
};

}  // namespace

Reject ClassifyWindow(const WindowFacts& f) {
    if (!f.visible) return Reject::NotVisible;
    if (f.ownProcess) return Reject::OwnProcess;
    for (std::wstring_view cls : kShellClasses) {
        if (f.cls == cls) return Reject::ShellSurface;
    }
    if (f.toolWindow) return Reject::ToolWindow;
    if (f.hasOwner && !f.appWindow) return Reject::Owned;
    if (f.noActivate && !f.appWindow) return Reject::NoActivate;
    if (f.title.empty()) return Reject::NoTitle;
    if (f.zeroSize && !f.minimized) return Reject::ZeroSize;

    if (f.cloakedByApp) return Reject::CloakedByApp;
    if (f.cloakedByShell) {
        // The shell cloaks every window that sits on another virtual desktop; those are real
        // and wanted. A shell-cloaked window on the current desktop is a suspended store app
        // or similar placeholder with nothing on screen.
        if (!f.desktopKnown) return Reject::CloakedUnknownDesktop;
        if (f.onCurrentDesktop) return Reject::CloakedOnCurrentDesktop;
    }
    return Reject::None;
}

const char* RejectName(Reject reject) {
    switch (reject) {
        case Reject::None: return "kept";
        case Reject::NotVisible: return "not-visible";
        case Reject::NoTitle: return "no-title";
        case Reject::OwnProcess: return "own-process";
        case Reject::ShellSurface: return "shell-surface";
        case Reject::ToolWindow: return "tool-window";
        case Reject::Owned: return "owned";
        case Reject::NoActivate: return "no-activate";
        case Reject::ZeroSize: return "zero-size";
        case Reject::CloakedByApp: return "cloaked-by-app";
        case Reject::CloakedOnCurrentDesktop: return "cloaked-current-desktop";
        case Reject::CloakedUnknownDesktop: return "cloaked-unknown-desktop";
    }
    return "?";
}

}  // namespace reopener
