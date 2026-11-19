#pragma once

#include <windows.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace reopener {

enum class DesktopMethod {
    Auto,      // request only: the best method that passes its self-test
    Internal,  // undocumented shell interfaces: moves windows, switches and creates silently
    Keyboard,  // synthesised Win+Ctrl shortcuts: switches and creates, cannot move windows
    None,      // leave virtual desktops alone
};

const char* DesktopMethodName(DesktopMethod method);
std::optional<DesktopMethod> ParseDesktopMethod(std::string_view text);

// Changes virtual desktops: moves windows between them, switches, creates. Reading which
// desktop a window is on stays with VirtualDesktopReader, which uses documented calls only.
// COM must be initialised on the calling thread.
class VirtualDesktopController {
public:
    explicit VirtualDesktopController(DesktopMethod requested = DesktopMethod::Auto);
    ~VirtualDesktopController();
    VirtualDesktopController(const VirtualDesktopController&) = delete;
    VirtualDesktopController& operator=(const VirtualDesktopController&) = delete;

    // The method in use: Internal, Keyboard or None.
    DesktopMethod Method() const { return method_; }
    // Why the internal method is not in use. Empty when it is.
    const std::string& Note() const { return note_; }

    bool CanMoveWindows() const { return method_ == DesktopMethod::Internal; }
    bool CanSwitch() const { return method_ != DesktopMethod::None; }

    // Desktops in Task View order and the one on screen, read fresh on every call.
    std::vector<GUID> Desktops() const;
    std::optional<GUID> Current() const;

    // Moves another process's window to a desktop without switching to it.
    bool MoveWindow(HWND hwnd, const GUID& desktop, std::string* error);
    bool SwitchTo(const GUID& desktop, std::string* error);
    // Adds a desktop at the end and returns its ID. The desktop on screen stays the same.
    std::optional<GUID> CreateDesktop(std::string* error);
    // Removes a desktop; its windows move to the neighbouring one. Internal method only.
    bool RemoveDesktop(const GUID& desktop, std::string* error);

private:
    struct Internal;

    bool ConnectInternal(std::string* why);
    bool SelfTestInternal(std::string* why);

    DesktopMethod method_ = DesktopMethod::None;
    std::string note_;
    std::unique_ptr<Internal> internal_;
};

}  // namespace reopener
