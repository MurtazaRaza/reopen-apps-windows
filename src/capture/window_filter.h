#pragma once

#include <string>

namespace reopener {

// Everything the keep-or-drop decision needs, gathered up front so the decision itself is a
// pure function that can be unit tested.
struct WindowFacts {
    std::wstring title;
    std::wstring cls;
    bool visible = false;
    bool toolWindow = false;   // WS_EX_TOOLWINDOW
    bool appWindow = false;    // WS_EX_APPWINDOW
    bool noActivate = false;   // WS_EX_NOACTIVATE
    bool hasOwner = false;
    bool minimized = false;
    bool zeroSize = false;
    bool ownProcess = false;
    bool cloakedByApp = false;    // DWM_CLOAKED_APP
    bool cloakedByShell = false;  // DWM_CLOAKED_SHELL or DWM_CLOAKED_INHERITED
    bool desktopKnown = false;    // the shell reported a virtual desktop for it
    bool onCurrentDesktop = false;
};

enum class Reject {
    None,
    NotVisible,
    NoTitle,
    OwnProcess,
    ShellSurface,
    ToolWindow,
    Owned,
    NoActivate,
    ZeroSize,
    CloakedByApp,
    CloakedOnCurrentDesktop,
    CloakedUnknownDesktop,
};

// Decides whether a top-level window is one a user would expect to get back: roughly the set
// Alt-Tab shows, across every virtual desktop.
Reject ClassifyWindow(const WindowFacts& facts);

const char* RejectName(Reject reject);

}  // namespace reopener
