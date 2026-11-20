#pragma once

#include <windows.h>

#include <cstdint>
#include <unordered_map>

namespace reopener {

// Wakes the restore loop when a top-level window is shown, so a new window is noticed at once
// instead of at the next poll. Only one may exist at a time, on a thread that waits through
// Wait(), because Windows delivers the events as messages to that thread.
class WindowWatcher {
public:
    WindowWatcher();
    ~WindowWatcher();
    WindowWatcher(const WindowWatcher&) = delete;
    WindowWatcher& operator=(const WindowWatcher&) = delete;

    // Returns after timeoutMs, or shortly after a window was shown if that comes first.
    // Returns whether a window was shown. Works as a plain timed wait if the hooks failed.
    bool Wait(DWORD timeoutMs);

private:
    HWINEVENTHOOK shown_ = nullptr;
    HWINEVENTHOOK uncloaked_ = nullptr;
};

// Parent links between the processes running right now.
class ProcessTree {
public:
    static ProcessTree Capture();

    // Whether pid is the given ancestor or was started, directly or through other processes
    // that are still running, by it. A launcher that has already exited still counts as the
    // parent of what it started.
    bool IsDescendant(std::uint32_t pid, std::uint32_t ancestor) const;

private:
    std::unordered_map<std::uint32_t, std::uint32_t> parent_;
};

}  // namespace reopener
