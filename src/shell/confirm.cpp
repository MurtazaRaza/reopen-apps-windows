#include "shell/confirm.h"

#include <commctrl.h>

#include <string>

#include "core/log.h"
#include "core/strutil.h"
#include "shell/tray_icon.h"

namespace reopener {

namespace {

constexpr int kGoAhead = 100;

using TaskDialogIndirectFn = HRESULT(WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);

// Task dialogs come with version 6 of the common controls, which the manifest asks for. Looked
// up when needed, so that a program without that manifest (the unit tests) still loads.
TaskDialogIndirectFn FindTaskDialog() {
    HMODULE comctl = LoadLibraryW(L"comctl32.dll");
    if (!comctl) return nullptr;
    return reinterpret_cast<TaskDialogIndirectFn>(GetProcAddress(comctl, "TaskDialogIndirect"));
}

HRESULT CALLBACK OnDialogEvent(HWND hwnd, UINT notification, WPARAM, LPARAM, LONG_PTR) {
    // Opened from the tray or a hotkey, the dialog has to come to the front by itself.
    if (notification == TDN_CREATED) SetForegroundWindow(hwnd);
    return S_OK;
}

}  // namespace

const wchar_t* ExitButtonText(PowerAction action) {
    switch (action) {
        case PowerAction::Restart: return L"Restart";
        case PowerAction::Shutdown: return L"Shut down";
        case PowerAction::SignOut: return L"Sign out";
    }
    return L"OK";
}

bool ConfirmExit(HWND owner, PowerAction action, const ExitPreview& preview) {
    const std::wstring headline = ToWide(PreviewHeadline(preview));
    const std::wstring body = ToWide(PreviewBody(preview));
    const std::wstring footer =
        L"Nothing is forced closed: apps with unsaved work ask about it as usual. If you "
        L"cancel there, nothing is reopened.";

    const TaskDialogIndirectFn taskDialog = FindTaskDialog();
    if (!taskDialog) {
        const std::wstring text = headline + L"\n\n" + body + L"\n\n" + footer;
        return MessageBoxW(owner, text.c_str(), kConfirmTitle,
                           MB_OKCANCEL | MB_ICONQUESTION | MB_SETFOREGROUND) == IDOK;
    }

    const UINT dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    HICON icon = MakeGlyphIcon(GetSystemMetricsForDpi(SM_CXICON, dpi), -1, /*lightBackground=*/true);

    const TASKDIALOG_BUTTON buttons[] = {{kGoAhead, ExitButtonText(action)}};
    TASKDIALOGCONFIG config = {};
    config.cbSize = sizeof(config);
    config.hwndParent = owner;
    config.hInstance = GetModuleHandleW(nullptr);
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | (icon ? TDF_USE_HICON_MAIN : 0);
    config.pszWindowTitle = kConfirmTitle;
    config.hMainIcon = icon;
    config.pszMainInstruction = headline.c_str();
    config.pszContent = body.empty() ? nullptr : body.c_str();
    config.pszFooter = footer.c_str();
    config.pButtons = buttons;
    config.cButtons = 1;
    config.nDefaultButton = kGoAhead;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pfCallback = OnDialogEvent;

    int pressed = 0;
    const HRESULT hr = taskDialog(&config, &pressed, nullptr, nullptr);
    if (icon) DestroyIcon(icon);
    if (FAILED(hr)) {
        log::Error("the confirm dialog could not be shown (0x{:08x})", static_cast<unsigned>(hr));
        return false;
    }
    return pressed == kGoAhead;
}

}  // namespace reopener
