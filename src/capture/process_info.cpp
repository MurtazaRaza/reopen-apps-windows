#include "capture/process_info.h"

#include <winternl.h>

#include <appmodel.h>
#include <propidl.h>
#include <propsys.h>
#include <shellapi.h>

#include <vector>

namespace reopener {

namespace {

// Not in the public enum, but stable since Windows 8.1: returns a UNICODE_STRING followed by
// the command line text.
constexpr auto kProcessCommandLineInformation = static_cast<PROCESSINFOCLASS>(60);

// Offsets into the 64-bit PEB and RTL_USER_PROCESS_PARAMETERS. winternl.h keeps the fields we
// need opaque, and these have not moved in any 64-bit Windows release.
constexpr size_t kPebProcessParametersOffset = 0x20;
constexpr size_t kParamsCurrentDirectoryOffset = 0x38;

// PKEY_AppUserModel_ID, spelled out to avoid needing INITGUID in this translation unit.
constexpr PROPERTYKEY kPkeyAppUserModelId = {
    {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};

class ScopedHandle {
public:
    explicit ScopedHandle(HANDLE h = nullptr) : handle_(h) {}
    ~ScopedHandle() {
        if (handle_) CloseHandle(handle_);
    }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    HANDLE get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }

private:
    HANDLE handle_;
};

bool ReadImagePath(HANDLE process, std::wstring& out) {
    std::wstring buffer(32768, L'\0');
    DWORD size = static_cast<DWORD>(buffer.size());
    if (!QueryFullProcessImageNameW(process, 0, buffer.data(), &size)) return false;
    buffer.resize(size);
    out = std::move(buffer);
    return true;
}

bool ReadCommandLine(HANDLE process, std::wstring& out) {
    ULONG needed = 0;
    NtQueryInformationProcess(process, kProcessCommandLineInformation, nullptr, 0, &needed);
    if (needed < sizeof(UNICODE_STRING)) return false;

    std::vector<BYTE> buffer(needed + sizeof(wchar_t));
    const NTSTATUS status =
        NtQueryInformationProcess(process, kProcessCommandLineInformation, buffer.data(),
                                  static_cast<ULONG>(buffer.size()), &needed);
    if (status < 0) return false;

    const auto* text = reinterpret_cast<const UNICODE_STRING*>(buffer.data());
    if (!text->Buffer) return false;
    out.assign(text->Buffer, text->Length / sizeof(wchar_t));
    return true;
}

bool ReadCurrentDirectory(HANDLE process, std::wstring& out) {
    BOOL wow64 = FALSE;
    (void)IsWow64Process(process, &wow64);

    PROCESS_BASIC_INFORMATION basic{};
    if (NtQueryInformationProcess(process, ProcessBasicInformation, &basic, sizeof(basic),
                                  nullptr) < 0 ||
        !basic.PebBaseAddress) {
        return false;
    }

    const auto* peb = reinterpret_cast<const BYTE*>(basic.PebBaseAddress);
    ULONG_PTR params = 0;
    if (!ReadProcessMemory(process, peb + kPebProcessParametersOffset, &params, sizeof(params),
                           nullptr) ||
        !params) {
        return false;
    }

    UNICODE_STRING dir{};
    if (!ReadProcessMemory(process,
                           reinterpret_cast<const BYTE*>(params) + kParamsCurrentDirectoryOffset,
                           &dir, sizeof(dir), nullptr) ||
        !dir.Buffer || dir.Length == 0 || dir.Length > 65534) {
        return false;
    }

    std::wstring text(dir.Length / sizeof(wchar_t), L'\0');
    if (!ReadProcessMemory(process, dir.Buffer, text.data(), dir.Length, nullptr)) return false;

    // "C:\foo\" -> "C:\foo", but keep the slash on a drive root.
    if (text.size() > 3 && text.back() == L'\\') text.pop_back();
    out = std::move(text);
    return true;
}

// Returns false when the token could not be inspected.
bool ReadElevation(HANDLE process, bool& elevated) {
    HANDLE rawToken = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &rawToken)) return false;
    ScopedHandle token(rawToken);

    TOKEN_ELEVATION info{};
    DWORD size = 0;
    if (!GetTokenInformation(token.get(), TokenElevation, &info, sizeof(info), &size)) {
        return false;
    }
    elevated = info.TokenIsElevated != 0;
    return true;
}

std::wstring ReadPackageAumid(HANDLE process) {
    UINT32 length = 0;
    if (GetApplicationUserModelId(process, &length, nullptr) != ERROR_INSUFFICIENT_BUFFER ||
        length == 0) {
        return {};
    }
    std::wstring id(length, L'\0');
    if (GetApplicationUserModelId(process, &length, id.data()) != ERROR_SUCCESS) return {};
    id.resize(wcsnlen(id.c_str(), id.size()));
    return id;
}

}  // namespace

ProcessInfo QueryProcess(DWORD pid) {
    ProcessInfo info;
    info.pid = pid;

    ScopedHandle limited(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!limited) {
        // Not even limited access: a protected or higher-privileged process.
        info.elevated = true;
        return info;
    }

    ReadImagePath(limited.get(), info.exePath);
    info.packageAumid = ReadPackageAumid(limited.get());

    bool elevated = false;
    if (ReadElevation(limited.get(), elevated)) {
        info.elevated = elevated;
    } else {
        info.elevated = true;
    }

    info.haveCommandLine = ReadCommandLine(limited.get(), info.commandLine);

    // Reading the working directory needs to look inside the process.
    ScopedHandle full(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid));
    if (full) {
        if (!info.haveCommandLine) {
            info.haveCommandLine = ReadCommandLine(full.get(), info.commandLine);
        }
        ReadCurrentDirectory(full.get(), info.cwd);
    }
    return info;
}

std::wstring WindowAumid(HWND hwnd) {
    IPropertyStore* store = nullptr;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store))) || !store) return {};

    std::wstring result;
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(store->GetValue(kPkeyAppUserModelId, &value))) {
        if (value.vt == VT_LPWSTR && value.pwszVal) result = value.pwszVal;
        PropVariantClear(&value);
    }
    store->Release();
    return result;
}

}  // namespace reopener
