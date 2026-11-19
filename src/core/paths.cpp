#include "core/paths.h"

#include <windows.h>

#include <shlobj.h>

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

}  // namespace

std::filesystem::path DataDir() {
    std::filesystem::path dir = ResolveDataDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::filesystem::path SnapshotPath() { return DataDir() / L"snapshot.json"; }

std::filesystem::path LogDir() {
    std::filesystem::path dir = DataDir() / L"logs";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

}  // namespace reopener
