#include "restore/window_watcher.h"

#include <tlhelp32.h>

#include <atomic>

#include "core/log.h"

namespace reopener {

namespace {

// Apps show several windows in a burst (splash, main window, tool windows). Waiting this long
// after the first one lets the burst finish before the caller rescans.
constexpr DWORD kBurstMs = 100;

std::atomic<bool> g_windowShown{false};

void CALLBACK OnWinEvent(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG idChild, DWORD,
                         DWORD) {
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return;  // a child control, not a window
    g_windowShown.store(true, std::memory_order_relaxed);
}

// Waits while dispatching messages, which is how out-of-context events reach OnWinEvent.
// Stops early when stopOnEvent is set and an event arrived.
void PumpFor(DWORD ms, bool stopOnEvent) {
    const ULONGLONG deadline = GetTickCount64() + ms;
    while (true) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (stopOnEvent && g_windowShown.load(std::memory_order_relaxed)) return;
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(deadline - now),
                                  QS_ALLINPUT);
    }
}

}  // namespace

WindowWatcher::WindowWatcher() {
    const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    shown_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, OnWinEvent, 0, 0,
                             flags);
    // A window moved here from another virtual desktop is uncloaked, not shown.
    uncloaked_ = SetWinEventHook(EVENT_OBJECT_UNCLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr,
                                 OnWinEvent, 0, 0, flags);
    if (!shown_) log::Warn("could not watch for new windows; polling only");
}

WindowWatcher::~WindowWatcher() {
    if (shown_) UnhookWinEvent(shown_);
    if (uncloaked_) UnhookWinEvent(uncloaked_);
}

bool WindowWatcher::Wait(DWORD timeoutMs) {
    PumpFor(timeoutMs, /*stopOnEvent=*/true);
    const bool shown = g_windowShown.load(std::memory_order_relaxed);
    if (shown) {
        PumpFor(kBurstMs, /*stopOnEvent=*/false);
        g_windowShown.store(false, std::memory_order_relaxed);
    }
    return shown;
}

ProcessTree ProcessTree::Capture() {
    ProcessTree tree;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return tree;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            tree.parent_[entry.th32ProcessID] = entry.th32ParentProcessID;
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return tree;
}

bool ProcessTree::IsDescendant(std::uint32_t pid, std::uint32_t ancestor) const {
    if (pid == 0 || ancestor == 0) return false;
    // The depth limit guards against a cycle, which recycled process IDs can produce.
    for (int depth = 0; depth < 32; ++depth) {
        if (pid == ancestor) return true;
        const auto it = parent_.find(pid);
        if (it == parent_.end() || it->second == 0 || it->second == pid) return false;
        pid = it->second;
    }
    return false;
}

}  // namespace reopener
