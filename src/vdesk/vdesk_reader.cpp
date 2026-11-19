#include "vdesk/vdesk_reader.h"

#include <objbase.h>
#include <shobjidl.h>

#include <cstring>

#include "core/log.h"
#include "core/strutil.h"

namespace reopener {

namespace {

constexpr wchar_t kVirtualDesktopsKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops";

std::vector<BYTE> ReadBinaryValue(const wchar_t* subkey, const wchar_t* value) {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, subkey, value, RRF_RT_REG_BINARY, nullptr, nullptr,
                     &size) != ERROR_SUCCESS ||
        size == 0) {
        return {};
    }
    std::vector<BYTE> data(size);
    if (RegGetValueW(HKEY_CURRENT_USER, subkey, value, RRF_RT_REG_BINARY, nullptr, data.data(),
                     &size) != ERROR_SUCCESS) {
        return {};
    }
    data.resize(size);
    return data;
}

std::wstring ReadStringValue(const std::wstring& subkey, const wchar_t* value) {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, subkey.c_str(), value, RRF_RT_REG_SZ, nullptr, nullptr,
                     &size) != ERROR_SUCCESS ||
        size < sizeof(wchar_t)) {
        return {};
    }
    std::wstring text(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, subkey.c_str(), value, RRF_RT_REG_SZ, nullptr,
                     text.data(), &size) != ERROR_SUCCESS) {
        return {};
    }
    text.resize(wcsnlen(text.c_str(), text.size()));
    return text;
}

}  // namespace

std::wstring GuidToString(const GUID& guid) {
    wchar_t buffer[64] = {};
    const int n = StringFromGUID2(guid, buffer, static_cast<int>(std::size(buffer)));
    return n > 1 ? std::wstring(buffer, static_cast<size_t>(n - 1)) : std::wstring();
}

std::optional<GUID> ParseGuid(const std::wstring& text) {
    GUID id{};
    if (FAILED(CLSIDFromString(text.c_str(), &id))) return std::nullopt;
    return id;
}

DesktopState ReadDesktopState() {
    DesktopState state;
    const std::vector<BYTE> ids = ReadBinaryValue(kVirtualDesktopsKey, L"VirtualDesktopIDs");
    for (size_t offset = 0; offset + sizeof(GUID) <= ids.size(); offset += sizeof(GUID)) {
        DesktopInfo info;
        std::memcpy(&info.id, ids.data() + offset, sizeof(GUID));
        const std::wstring nameKey =
            std::wstring(kVirtualDesktopsKey) + L"\\Desktops\\" + GuidToString(info.id);
        info.name = ReadStringValue(nameKey, L"Name");
        state.desktops.push_back(std::move(info));
    }

    const std::vector<BYTE> current = ReadBinaryValue(kVirtualDesktopsKey, L"CurrentVirtualDesktop");
    if (current.size() == sizeof(GUID)) {
        GUID id;
        std::memcpy(&id, current.data(), sizeof(GUID));
        state.current = id;
    }
    return state;
}

VirtualDesktopReader::VirtualDesktopReader() {
    const HRESULT hr = CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_ALL,
                                        IID_PPV_ARGS(&manager_));
    if (FAILED(hr)) {
        manager_ = nullptr;
        log::Warn("IVirtualDesktopManager unavailable (hr=0x{:08x})", static_cast<unsigned>(hr));
    }
    LoadFromRegistry();
}

VirtualDesktopReader::~VirtualDesktopReader() {
    if (manager_) manager_->Release();
}

void VirtualDesktopReader::LoadFromRegistry() {
    DesktopState state = ReadDesktopState();
    desktops_ = std::move(state.desktops);
    current_ = state.current;
}

std::optional<GUID> VirtualDesktopReader::WindowDesktop(HWND hwnd) const {
    if (!manager_) return std::nullopt;
    GUID id{};
    if (FAILED(manager_->GetWindowDesktopId(hwnd, &id))) return std::nullopt;
    if (IsEqualGUID(id, GUID_NULL)) return std::nullopt;
    return id;
}

std::optional<bool> VirtualDesktopReader::IsOnCurrentDesktop(HWND hwnd) const {
    if (!manager_) return std::nullopt;
    BOOL onCurrent = FALSE;
    if (FAILED(manager_->IsWindowOnCurrentVirtualDesktop(hwnd, &onCurrent))) return std::nullopt;
    return onCurrent != FALSE;
}

int VirtualDesktopReader::IndexOf(const GUID& id) const {
    for (size_t i = 0; i < desktops_.size(); ++i) {
        if (IsEqualGUID(desktops_[i].id, id)) return static_cast<int>(i);
    }
    return -1;
}

void VirtualDesktopReader::SetCurrentDesktopIfUnknown(const GUID& id) {
    if (!current_) current_ = id;
    // With a single desktop that was never added to, the shell keeps no ID list at all.
    if (desktops_.empty()) desktops_.push_back(DesktopInfo{id, L""});
}

}  // namespace reopener
