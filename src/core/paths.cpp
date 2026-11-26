#include "core/paths.h"

#include <windows.h>

#include <appmodel.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <string>
#include <system_error>

namespace reopener {

namespace {

std::filesystem::path ResolveDataDir() {
    wchar_t overrideDir[MAX_PATH * 4];
    const DWORD n = GetEnvironmentVariableW(L"REOPENER_DATA_DIR", overrideDir,
                                            static_cast<DWORD>(std::size(overrideDir)));
    if (n > 0 && n < std::size(overrideDir)) return std::filesystem::path(overrideDir);

    PWSTR local = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &local))) {
        base = local;
    } else {
        base = std::filesystem::temp_directory_path();
    }
    CoTaskMemFree(local);
    return base / L"Reopener";
}

DWORD ParentOf(DWORD pid) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    DWORD parent = 0;
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == pid) {
            parent = entry.th32ParentProcessID;
            break;
        }
    }
    CloseHandle(snapshot);
    return parent;
}

}  // namespace

std::filesystem::path DataDir() {
    std::filesystem::path dir = ResolveDataDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::filesystem::path SnapshotPath() { return DataDir() / L"snapshot.json"; }

std::string RedirectingPackage() {
    if (GetEnvironmentVariableW(L"REOPENER_DATA_DIR", nullptr, 0) > 0) return {};

    // A process started from a packaged app can have its AppData redirected without having the
    // package's identity itself (seen with the Claude app's terminal), so the parents are
    // asked too, and then the redirection is checked for real.
    std::wstring family;
    DWORD pid = GetCurrentProcessId();
    for (int depth = 0; depth < 12 && pid != 0 && family.empty(); ++depth) {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (process) {
            UINT32 length = 0;
            if (GetPackageFamilyName(process, &length, nullptr) == ERROR_INSUFFICIENT_BUFFER && length > 0) {
                std::wstring name(length, L'\0');
                if (GetPackageFamilyName(process, &length, name.data()) == ERROR_SUCCESS) {
                    name.resize(length - 1);
                    family = name;
                }
            }
            CloseHandle(process);
        }
        pid = ParentOf(pid);
    }
    if (family.empty()) return {};

    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return {};
    const std::filesystem::path packageCopy =
        std::filesystem::path(local) / L"Packages" / family / L"LocalCache" / L"Local" / L"Reopener";
    CoTaskMemFree(local);

    // Writing to the data folder lands in the package's copy only when redirected.
    const std::wstring marker = L".redirect-check-" + std::to_wstring(GetCurrentProcessId());
    const std::filesystem::path written = DataDir() / marker;
    HANDLE file = CreateFileW(written.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    std::error_code ec;
    const bool redirected = std::filesystem::exists(packageCopy / marker, ec);
    CloseHandle(file);
    if (!redirected) return {};

    std::string out;
    for (const wchar_t c : family) out += c < 128 ? static_cast<char>(c) : '?';
    return out;
}

std::filesystem::path LogDir() {
    std::filesystem::path dir = DataDir() / L"logs";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

}  // namespace reopener
