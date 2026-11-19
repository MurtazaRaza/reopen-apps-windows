#include "vdesk/vdesk_controller.h"

#include <objbase.h>
#include <servprov.h>
#include <wrl/client.h>

#include <algorithm>
#include <format>
#include <functional>

#include "core/log.h"
#include "core/strutil.h"
#include "vdesk/vdesk_interfaces.h"
#include "vdesk/vdesk_reader.h"

namespace reopener {

using Microsoft::WRL::ComPtr;
using namespace vdesk_internal;

namespace {

constexpr DWORD kSwitchTimeoutMs = 2000;
constexpr DWORD kPollMs = 25;

std::string Hr(HRESULT hr) {
    return std::format("0x{:08x}", static_cast<unsigned>(hr));
}

void SetError(std::string* error, std::string text) {
    if (error) *error = std::move(text);
}

// The shell process went away (Explorer restarted); the proxies we hold are dead.
bool IsDisconnected(HRESULT hr) {
    return hr == RPC_E_DISCONNECTED || hr == RPC_E_SERVER_DIED || hr == RPC_E_SERVER_DIED_DNE ||
           hr == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) ||
           hr == HRESULT_FROM_WIN32(RPC_S_CALL_FAILED);
}

bool WaitUntil(DWORD timeoutMs, const std::function<bool()>& done) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        if (done()) return true;
        if (GetTickCount64() >= deadline) return false;
        Sleep(kPollMs);
    }
}

int IndexOf(const std::vector<GUID>& ids, const GUID& id) {
    for (size_t i = 0; i < ids.size(); ++i) {
        if (IsEqualGUID(ids[i], id)) return static_cast<int>(i);
    }
    return -1;
}

std::vector<GUID> RegistryDesktops(const DesktopState& state) {
    std::vector<GUID> ids;
    for (const DesktopInfo& d : state.desktops) ids.push_back(d.id);
    // A single desktop that was never added to has no list, only (sometimes) a current ID.
    if (ids.empty() && state.current) ids.push_back(*state.current);
    return ids;
}

// Presses the keys in order and releases them in reverse, as one input batch so nothing the
// user types can land in the middle.
bool SendChord(std::initializer_list<WORD> keys) {
    std::vector<INPUT> inputs;
    const auto add = [&inputs](WORD vk, bool up) {
        INPUT input{};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = vk;
        input.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0u);
        if (vk == VK_LWIN || vk == VK_LEFT || vk == VK_RIGHT) {
            input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        }
        inputs.push_back(input);
    };
    for (WORD vk : keys) add(vk, false);
    for (auto it = std::rbegin(keys); it != std::rend(keys); ++it) add(*it, true);
    const UINT sent = SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    return sent == inputs.size();
}

}  // namespace

const char* DesktopMethodName(DesktopMethod method) {
    switch (method) {
        case DesktopMethod::Auto: return "auto";
        case DesktopMethod::Internal: return "internal";
        case DesktopMethod::Keyboard: return "keyboard";
        case DesktopMethod::None: return "none";
    }
    return "?";
}

std::optional<DesktopMethod> ParseDesktopMethod(std::string_view text) {
    const std::string lower = ToLowerAscii(std::string(text));
    for (DesktopMethod m : {DesktopMethod::Auto, DesktopMethod::Internal, DesktopMethod::Keyboard,
                            DesktopMethod::None}) {
        if (lower == DesktopMethodName(m)) return m;
    }
    return std::nullopt;
}

struct VirtualDesktopController::Internal {
    ComPtr<IServiceProvider> shell;
    ComPtr<IVirtualDesktopManagerInternal> manager;
    ComPtr<IApplicationViewCollection> views;

    // Runs a call against the shell, reconnecting once if Explorer was restarted meanwhile.
    HRESULT Call(VirtualDesktopController& owner, const std::function<HRESULT()>& call) {
        HRESULT hr = call();
        if (IsDisconnected(hr)) {
            log::Warn("virtual desktop interfaces disconnected ({}); reconnecting", Hr(hr));
            std::string why;
            if (owner.ConnectInternal(&why)) hr = call();
        }
        return hr;
    }

    HRESULT List(std::vector<GUID>* ids) {
        ids->clear();
        ComPtr<IObjectArray> array;
        HRESULT hr = manager->GetDesktops(&array);
        if (FAILED(hr)) return hr;
        if (!array) return E_POINTER;
        UINT count = 0;
        hr = array->GetCount(&count);
        if (FAILED(hr)) return hr;
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IVirtualDesktop> desktop;
            hr = array->GetAt(i, IID_PPV_ARGS(&desktop));
            if (FAILED(hr)) return hr;
            GUID id{};
            hr = desktop->GetId(&id);
            if (FAILED(hr)) return hr;
            ids->push_back(id);
        }
        return S_OK;
    }

    HRESULT CurrentId(GUID* id) {
        ComPtr<IVirtualDesktop> desktop;
        const HRESULT hr = manager->GetCurrentDesktop(&desktop);
        if (FAILED(hr)) return hr;
        if (!desktop) return E_POINTER;
        return desktop->GetId(id);
    }

    HRESULT Find(const GUID& id, ComPtr<IVirtualDesktop>* desktop) {
        const HRESULT hr = manager->FindDesktop(&id, desktop->ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr) && !*desktop) return E_POINTER;
        return hr;
    }
};

VirtualDesktopController::VirtualDesktopController(DesktopMethod requested) {
    if (requested == DesktopMethod::None) {
        note_ = "virtual desktops were turned off for this run";
        return;
    }

    if (requested == DesktopMethod::Auto || requested == DesktopMethod::Internal) {
        std::string why;
        if (ConnectInternal(&why) && SelfTestInternal(&why)) {
            method_ = DesktopMethod::Internal;
            return;
        }
        internal_.reset();
        note_ = why;
        log::Warn("internal virtual desktop interfaces not usable: {}", why);
        if (requested == DesktopMethod::Internal) return;  // asked for it specifically
    } else {
        note_ = "the keyboard method was requested";
    }

    method_ = DesktopMethod::Keyboard;
}

VirtualDesktopController::~VirtualDesktopController() = default;

bool VirtualDesktopController::ConnectInternal(std::string* why) {
    auto fresh = std::make_unique<Internal>();
    HRESULT hr = CoCreateInstance(kClsidImmersiveShell, nullptr, CLSCTX_LOCAL_SERVER,
                                  IID_PPV_ARGS(&fresh->shell));
    if (FAILED(hr)) {
        SetError(why, "the shell did not answer (" + Hr(hr) + ")");
        return false;
    }
    hr = fresh->shell->QueryService(kClsidVirtualDesktopManagerInternal,
                                    __uuidof(IVirtualDesktopManagerInternal),
                                    reinterpret_cast<void**>(fresh->manager.GetAddressOf()));
    if (FAILED(hr) || !fresh->manager) {
        // E_NOINTERFACE here is the expected result on a Windows build whose method table
        // differs from the one this program knows.
        SetError(why, "this Windows build uses a desktop manager this program does not know (" +
                          Hr(hr) + ")");
        return false;
    }
    hr = fresh->shell->QueryService(__uuidof(IApplicationViewCollection),
                                    __uuidof(IApplicationViewCollection),
                                    reinterpret_cast<void**>(fresh->views.GetAddressOf()));
    if (FAILED(hr) || !fresh->views) {
        SetError(why, "this Windows build uses a window list this program does not know (" +
                          Hr(hr) + ")");
        return false;
    }
    internal_ = std::move(fresh);
    return true;
}

// Read-only checks that the interfaces behave as declared before anything is changed through
// them: the desktop list must be self-consistent and must agree with what the shell wrote to
// the registry.
bool VirtualDesktopController::SelfTestInternal(std::string* why) {
    UINT count = 0;
    HRESULT hr = internal_->manager->GetCount(&count);
    if (FAILED(hr)) {
        SetError(why, "self-test: desktop count failed (" + Hr(hr) + ")");
        return false;
    }
    std::vector<GUID> ids;
    hr = internal_->List(&ids);
    if (FAILED(hr)) {
        SetError(why, "self-test: desktop list failed (" + Hr(hr) + ")");
        return false;
    }
    if (count == 0 || ids.size() != count) {
        SetError(why, std::format("self-test: the count ({}) and the list ({}) disagree", count,
                                  ids.size()));
        return false;
    }
    for (size_t i = 0; i < ids.size(); ++i) {
        if (IsEqualGUID(ids[i], GUID_NULL) || IndexOf(ids, ids[i]) != static_cast<int>(i)) {
            SetError(why, "self-test: the desktop list has an empty or repeated ID");
            return false;
        }
    }
    GUID current{};
    hr = internal_->CurrentId(&current);
    if (FAILED(hr) || IndexOf(ids, current) < 0) {
        SetError(why, "self-test: the current desktop is not in the list (" + Hr(hr) + ")");
        return false;
    }

    // The registry is written by the shell a moment after a change, so allow it to catch up.
    const auto agrees = [&ids] {
        const std::vector<GUID> fromRegistry = RegistryDesktops(ReadDesktopState());
        if (fromRegistry.empty()) return ids.size() == 1;  // nothing recorded for one desktop
        if (fromRegistry.size() != ids.size()) return false;
        for (size_t i = 0; i < ids.size(); ++i) {
            if (!IsEqualGUID(ids[i], fromRegistry[i])) return false;
        }
        return true;
    };
    if (!WaitUntil(500, agrees)) {
        SetError(why, "self-test: the desktop list does not match the registry");
        return false;
    }
    return true;
}

std::vector<GUID> VirtualDesktopController::Desktops() const {
    if (method_ == DesktopMethod::Internal) {
        std::vector<GUID> ids;
        auto* self = const_cast<VirtualDesktopController*>(this);
        const HRESULT hr =
            internal_->Call(*self, [self, &ids] { return self->internal_->List(&ids); });
        if (SUCCEEDED(hr)) return ids;
        log::Warn("desktop list failed ({}); using the registry", Hr(hr));
    }
    return RegistryDesktops(ReadDesktopState());
}

std::optional<GUID> VirtualDesktopController::Current() const {
    if (method_ == DesktopMethod::Internal) {
        GUID id{};
        auto* self = const_cast<VirtualDesktopController*>(this);
        const HRESULT hr =
            internal_->Call(*self, [self, &id] { return self->internal_->CurrentId(&id); });
        if (SUCCEEDED(hr)) return id;
        log::Warn("current desktop failed ({}); using the registry", Hr(hr));
    }
    return ReadDesktopState().current;
}

bool VirtualDesktopController::MoveWindow(HWND hwnd, const GUID& desktop, std::string* error) {
    if (method_ != DesktopMethod::Internal) {
        SetError(error, "moving windows between desktops is not possible with the " +
                            std::string(DesktopMethodName(method_)) + " method");
        return false;
    }
    if (!IsWindow(hwnd)) {
        SetError(error, "the window no longer exists");
        return false;
    }

    const char* step = "";
    BOOL canMove = TRUE;
    const HRESULT hr = internal_->Call(*this, [&]() -> HRESULT {
        step = "the shell does not track this window";
        ComPtr<IApplicationView> view;
        HRESULT r = internal_->views->GetViewForHwnd(hwnd, &view);
        if (FAILED(r)) return r;
        if (!view) return E_POINTER;

        step = "the target desktop no longer exists";
        ComPtr<IVirtualDesktop> target;
        r = internal_->Find(desktop, &target);
        if (FAILED(r)) return r;

        step = "the shell would not say whether the window can move";
        r = internal_->manager->CanViewMoveDesktops(view.Get(), &canMove);
        if (FAILED(r)) return r;
        if (!canMove) return S_FALSE;

        step = "the shell refused to move the window";
        return internal_->manager->MoveViewToDesktop(view.Get(), target.Get());
    });

    if (hr == S_FALSE && !canMove) {
        SetError(error, "this window cannot be moved between desktops");
        return false;
    }
    if (FAILED(hr)) {
        SetError(error, std::string(step) + " (" + Hr(hr) + ")");
        return false;
    }
    return true;
}

bool VirtualDesktopController::SwitchTo(const GUID& desktop, std::string* error) {
    if (method_ == DesktopMethod::None) {
        SetError(error, "virtual desktops are turned off");
        return false;
    }

    if (method_ == DesktopMethod::Internal) {
        const char* step = "";
        const HRESULT hr = internal_->Call(*this, [&]() -> HRESULT {
            step = "the target desktop no longer exists";
            ComPtr<IVirtualDesktop> target;
            HRESULT r = internal_->Find(desktop, &target);
            if (FAILED(r)) return r;
            step = "the shell refused to switch desktops";
            return internal_->manager->SwitchDesktop(target.Get());
        });
        if (FAILED(hr)) {
            SetError(error, std::string(step) + " (" + Hr(hr) + ")");
            return false;
        }
        if (!WaitUntil(kSwitchTimeoutMs, [this, &desktop] {
                const std::optional<GUID> now = Current();
                return now && IsEqualGUID(*now, desktop);
            })) {
            SetError(error, "the switch was accepted but the desktop did not change");
            return false;
        }
        return true;
    }

    // Keyboard: step left or right one desktop at a time, checking after each step that the
    // shell actually moved. The shortcut is ignored while an administrator window has focus.
    for (int step = 0; step < 64; ++step) {
        const DesktopState state = ReadDesktopState();
        const std::vector<GUID> ids = RegistryDesktops(state);
        const int target = IndexOf(ids, desktop);
        if (target < 0) {
            SetError(error, "the target desktop no longer exists");
            return false;
        }
        if (!state.current) {
            SetError(error, "Windows does not report which desktop is on screen");
            return false;
        }
        const int current = IndexOf(ids, *state.current);
        if (current == target) return true;

        const GUID before = *state.current;
        if (!SendChord({VK_LWIN, VK_CONTROL,
                        static_cast<WORD>(target > current ? VK_RIGHT : VK_LEFT)})) {
            SetError(error, "Windows blocked the desktop shortcut");
            return false;
        }
        if (!WaitUntil(kSwitchTimeoutMs, [&before] {
                const std::optional<GUID> now = ReadDesktopState().current;
                return now && !IsEqualGUID(*now, before);
            })) {
            SetError(error, "the desktop shortcut had no effect (an administrator window may "
                            "have focus)");
            return false;
        }
    }
    SetError(error, "could not reach the target desktop");
    return false;
}

std::optional<GUID> VirtualDesktopController::CreateDesktop(std::string* error) {
    if (method_ == DesktopMethod::None) {
        SetError(error, "virtual desktops are turned off");
        return std::nullopt;
    }

    if (method_ == DesktopMethod::Internal) {
        GUID id{};
        const HRESULT hr = internal_->Call(*this, [&]() -> HRESULT {
            ComPtr<IVirtualDesktop> created;
            const HRESULT r = internal_->manager->CreateDesktop(&created);
            if (FAILED(r)) return r;
            if (!created) return E_POINTER;
            return created->GetId(&id);
        });
        if (FAILED(hr)) {
            SetError(error, "the shell refused to add a desktop (" + Hr(hr) + ")");
            return std::nullopt;
        }
        // Everything that reads desktops through the registry should see it before we go on.
        WaitUntil(1000, [&id] { return IndexOf(RegistryDesktops(ReadDesktopState()), id) >= 0; });
        return id;
    }

    // Keyboard: Win+Ctrl+D adds a desktop at the end and switches to it; go back afterwards.
    const DesktopState before = ReadDesktopState();
    const size_t countBefore = RegistryDesktops(before).size();
    if (!SendChord({VK_LWIN, VK_CONTROL, 'D'})) {
        SetError(error, "Windows blocked the new-desktop shortcut");
        return std::nullopt;
    }
    if (!WaitUntil(kSwitchTimeoutMs, [countBefore] {
            return RegistryDesktops(ReadDesktopState()).size() > countBefore;
        })) {
        SetError(error, "the new-desktop shortcut had no effect (an administrator window may "
                        "have focus)");
        return std::nullopt;
    }
    const std::vector<GUID> after = RegistryDesktops(ReadDesktopState());
    const GUID created = after.back();
    if (before.current) {
        // Wait for the shell to finish switching to the new desktop before stepping back.
        WaitUntil(kSwitchTimeoutMs, [&created] {
            const std::optional<GUID> now = ReadDesktopState().current;
            return now && IsEqualGUID(*now, created);
        });
        std::string switchError;
        if (!SwitchTo(*before.current, &switchError)) {
            log::Warn("could not return to the previous desktop: {}", switchError);
        }
    }
    return created;
}

bool VirtualDesktopController::RemoveDesktop(const GUID& desktop, std::string* error) {
    if (method_ != DesktopMethod::Internal) {
        SetError(error, "removing a desktop needs the internal method");
        return false;
    }
    const char* step = "";
    const HRESULT hr = internal_->Call(*this, [&]() -> HRESULT {
        std::vector<GUID> ids;
        step = "could not list the desktops";
        HRESULT r = internal_->List(&ids);
        if (FAILED(r)) return r;
        const int index = IndexOf(ids, desktop);
        step = "the desktop no longer exists";
        if (index < 0) return E_INVALIDARG;
        step = "the last desktop cannot be removed";
        if (ids.size() < 2) return E_INVALIDARG;

        ComPtr<IVirtualDesktop> target;
        ComPtr<IVirtualDesktop> fallback;
        step = "the desktop no longer exists";
        r = internal_->Find(desktop, &target);
        if (FAILED(r)) return r;
        r = internal_->Find(ids[index > 0 ? index - 1 : 1], &fallback);
        if (FAILED(r)) return r;
        step = "the shell refused to remove the desktop";
        return internal_->manager->RemoveDesktop(target.Get(), fallback.Get());
    });
    if (FAILED(hr)) {
        SetError(error, std::string(step) + " (" + Hr(hr) + ")");
        return false;
    }
    return true;
}

}  // namespace reopener
