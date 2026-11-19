#pragma once

#include <windows.h>

#include <optional>
#include <string>
#include <vector>

struct IVirtualDesktopManager;

namespace reopener {

struct DesktopInfo {
    GUID id{};
    std::wstring name;
};

std::wstring GuidToString(const GUID& guid);
std::optional<GUID> ParseGuid(const std::wstring& text);  // accepts the "{...}" form

// What the shell has written to the registry about the user's desktops. With a single desktop
// that was never added to, the list is empty and current is unset.
struct DesktopState {
    std::vector<DesktopInfo> desktops;  // Task View order
    std::optional<GUID> current;
};
DesktopState ReadDesktopState();

// Read-only view of virtual desktops, using only documented surfaces: IVirtualDesktopManager
// for per-window queries and the shell's registry state for the ordered desktop list.
// COM must be initialised on the calling thread.
class VirtualDesktopReader {
public:
    VirtualDesktopReader();
    ~VirtualDesktopReader();
    VirtualDesktopReader(const VirtualDesktopReader&) = delete;
    VirtualDesktopReader& operator=(const VirtualDesktopReader&) = delete;

    bool Available() const { return manager_ != nullptr; }

    // The desktop a window lives on. Empty when the shell does not track the window.
    std::optional<GUID> WindowDesktop(HWND hwnd) const;
    std::optional<bool> IsOnCurrentDesktop(HWND hwnd) const;

    // Desktops in Task View order.
    const std::vector<DesktopInfo>& Desktops() const { return desktops_; }
    std::optional<GUID> CurrentDesktop() const { return current_; }
    int IndexOf(const GUID& id) const;  // -1 when not in the list

    // Used when the registry has no current-desktop value.
    void SetCurrentDesktopIfUnknown(const GUID& id);

private:
    void LoadFromRegistry();

    IVirtualDesktopManager* manager_ = nullptr;
    std::vector<DesktopInfo> desktops_;
    std::optional<GUID> current_;
};

}  // namespace reopener
