#include "adapters/adapter.h"

#include <windows.h>

#include <shlobj.h>

#include <fstream>
#include <sstream>

#include "adapters/chrome_adapter.h"
#include "adapters/cursor_adapter.h"
#include "adapters/explorer_adapter.h"
#include "adapters/generic_adapter.h"
#include "adapters/unity_adapter.h"
#include "core/strutil.h"

namespace reopener {

namespace {

std::string KnownFolder(const KNOWNFOLDERID& id) {
    wchar_t* path = nullptr;
    std::string result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path)) && path) {
        result = ToUtf8(path);
    }
    CoTaskMemFree(path);
    return result;
}

bool IsDirectory(const std::string& path) {
    const DWORD attributes = GetFileAttributesW(ToWide(path).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

}  // namespace

Probe SystemProbe() {
    Probe probe;
    probe.fileExists = [](const std::string& path) {
        const DWORD attributes = GetFileAttributesW(ToWide(path).c_str());
        return attributes != INVALID_FILE_ATTRIBUTES &&
               (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    };
    probe.folderExists = [](const std::string& location) {
        if (location.empty()) return false;
        // A drive or network path is checked on disk; anything else is a shell location
        // (This PC, a library, a search) and is asked of the shell.
        const bool drivePath = location.size() >= 3 && location[1] == ':' &&
                               (location[2] == '\\' || location[2] == '/');
        const bool uncPath = location.rfind("\\\\", 0) == 0;
        if (drivePath || uncPath) return IsDirectory(location);

        PIDLIST_ABSOLUTE pidl = nullptr;
        const HRESULT hr =
            SHParseDisplayName(ToWide(location).c_str(), nullptr, &pidl, 0, nullptr);
        if (pidl) CoTaskMemFree(pidl);
        return SUCCEEDED(hr);
    };
    probe.readFile = [](const std::string& path) {
        std::ifstream in(ToWide(path), std::ios::binary);
        if (!in) return std::string();
        std::stringstream buffer;
        buffer << in.rdbuf();
        return buffer.str();
    };
    probe.localAppData = KnownFolder(FOLDERID_LocalAppData);
    probe.roamingAppData = KnownFolder(FOLDERID_RoamingAppData);
    return probe;
}

const AppAdapter& AdapterFor(const AppRecord& app) {
    static const ExplorerAdapter explorer;
    static const UnityAdapter unity;
    static const CursorAdapter cursor;
    static const ChromeAdapter chrome;
    static const GenericAdapter generic;
    static const AppAdapter* const kAdapters[] = {&explorer, &unity, &cursor, &chrome, &generic};
    for (const AppAdapter* adapter : kAdapters) {
        if (adapter->Claims(app)) return *adapter;
    }
    return generic;
}

std::string FileNameOf(std::string_view path) {
    const size_t slash = path.find_last_of("\\/");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

std::string FolderOf(std::string_view path) {
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash));
}

std::string NormalizePath(std::string_view path) {
    std::string out = ToLowerAscii(path);
    for (char& c : out) {
        if (c == '/') c = '\\';
    }
    // "C:\" keeps its slash: without it the path means something else.
    while (out.size() > 3 && out.back() == '\\') out.pop_back();
    return out;
}

std::string ArgValue(const std::vector<std::string>& args, std::string_view name) {
    const std::string wanted = ToLowerAscii(name);
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string lower = ToLowerAscii(args[i]);
        if (lower == wanted) return i + 1 < args.size() ? args[i + 1] : std::string();
        if (lower.size() > wanted.size() && lower.compare(0, wanted.size(), wanted) == 0 &&
            lower[wanted.size()] == '=') {
            return args[i].substr(wanted.size() + 1);
        }
    }
    return {};
}

}  // namespace reopener
