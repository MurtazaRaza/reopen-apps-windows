#include "adapters/cursor_adapter.h"

#include <windows.h>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "core/strutil.h"

namespace reopener {

namespace {

using Json = nlohmann::ordered_json;

constexpr int kSameFolderBonus = 80;
constexpr char kDataFolder[] = "Cursor";  // under %APPDATA%
constexpr std::string_view kWorkspaceSuffix = ".code-workspace";

int HexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string PercentDecode(std::string_view text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && HexValue(text[i + 1]) >= 0 &&
            HexValue(text[i + 2]) >= 0) {
            out.push_back(static_cast<char>(HexValue(text[i + 1]) * 16 + HexValue(text[i + 2])));
            i += 2;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

// The decoded path part of a URI, with forward slashes: "/e:/Projs/thing".
std::string UriPath(const std::string& uri) {
    const size_t scheme = uri.find("://");
    if (scheme == std::string::npos) return {};
    const size_t path = uri.find('/', scheme + 3);
    if (path == std::string::npos) return {};
    const size_t end = uri.find_first_of("?#", path);
    const size_t length = end == std::string::npos ? std::string::npos : end - path;
    return PercentDecode(std::string_view(uri).substr(path, length));
}

void AddEntry(std::vector<CursorEntry>& entries, const Json& window) {
    if (!window.is_object()) return;
    CursorEntry entry;
    if (const auto folder = window.find("folder"); folder != window.end() && folder->is_string()) {
        entry.uri = folder->get<std::string>();
    } else if (const auto workspace = window.find("workspace");
               workspace != window.end() && workspace->is_object()) {
        entry.uri = workspace->value("configPath", "");
        entry.workspace = true;
    }
    if (entry.uri.empty()) return;  // a window with no folder open
    if (std::find(entries.begin(), entries.end(), entry) == entries.end()) {
        entries.push_back(std::move(entry));
    }
}

std::vector<std::string> TitleParts(const std::string& title) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        const size_t at = title.find(" - ", start);
        parts.push_back(title.substr(start, at == std::string::npos ? at : at - start));
        if (at == std::string::npos) break;
        start = at + 3;
    }
    return parts;
}

// Whether a piece of a window title names this entry. A remote folder is shown as
// "name [WSL: Ubuntu]".
bool Names(const std::string& part, const std::string& rootName) {
    if (rootName.empty()) return false;
    if (part == rootName) return true;
    return part.size() > rootName.size() + 2 && part.compare(0, rootName.size(), rootName) == 0 &&
           part.compare(rootName.size(), 2, " [") == 0;
}

std::string WindowUri(const WindowRecord& window) { return window.data.value("uri", ""); }

std::string ReadTextFile(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::stringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

}  // namespace

std::vector<CursorEntry> ParseCursorWindows(const std::string& storageJson) {
    std::vector<CursorEntry> entries;
    const Json root = Json::parse(storageJson, nullptr, /*allow_exceptions=*/false);
    if (!root.is_object()) return entries;
    const auto state = root.find("windowsState");
    if (state == root.end() || !state->is_object()) return entries;

    if (const auto opened = state->find("openedWindows");
        opened != state->end() && opened->is_array()) {
        for (const Json& window : *opened) AddEntry(entries, window);
    }
    if (const auto last = state->find("lastActiveWindow"); last != state->end()) {
        AddEntry(entries, *last);
    }
    return entries;
}

std::string CursorUriToPath(const std::string& uri) {
    if (ToLowerAscii(uri.substr(0, 7)) != "file://") return {};
    const size_t pathStart = uri.find('/', 7);
    const std::string host =
        uri.substr(7, pathStart == std::string::npos ? std::string::npos : pathStart - 7);
    std::string path = UriPath(uri);
    if (path.empty()) return {};

    std::replace(path.begin(), path.end(), '/', '\\');
    if (!host.empty()) return "\\\\" + host + path;  // file://server/share/x
    // "\e:\Projs" -> "E:\Projs"
    if (path.size() >= 3 && path[0] == '\\' && path[2] == ':') {
        path.erase(0, 1);
        if (path[0] >= 'a' && path[0] <= 'z') path[0] = static_cast<char>(path[0] - 'a' + 'A');
    }
    return path;
}

std::string CursorRootName(const CursorEntry& entry) {
    std::string path = UriPath(entry.uri);
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    std::string name = FileNameOf(path);
    if (!entry.workspace) return name;

    if (name.size() > kWorkspaceSuffix.size() &&
        ToLowerAscii(name.substr(name.size() - kWorkspaceSuffix.size())) == kWorkspaceSuffix) {
        name.erase(name.size() - kWorkspaceSuffix.size());
    }
    return name + " (Workspace)";
}

bool CursorRestoresAllWindows(const std::string& settingsJson) {
    // The file allows comments and trailing commas, so it is searched rather than parsed.
    static constexpr std::string_view kKey = "\"window.restoreWindows\"";
    size_t at = 0;
    while ((at = settingsJson.find(kKey, at)) != std::string::npos) {
        const size_t lineStart = settingsJson.rfind('\n', at) + 1;  // npos + 1 == 0
        const bool commented =
            settingsJson.substr(lineStart, at - lineStart).find("//") != std::string::npos;
        at += kKey.size();
        if (commented) continue;

        const size_t colon = settingsJson.find(':', at);
        const size_t open = colon == std::string::npos ? colon : settingsJson.find('"', colon);
        const size_t close = open == std::string::npos ? open : settingsJson.find('"', open + 1);
        if (close == std::string::npos) return true;
        const std::string value = settingsJson.substr(open + 1, close - open - 1);
        return value == "all" || value == "preserve";
    }
    return true;  // the default is "all"
}

bool CursorAdapter::Claims(const AppRecord& app) const {
    return ToLowerAscii(FileNameOf(app.exe)) == "cursor.exe";
}

void CursorAdapter::Assign(AppRecord& app, const std::vector<CursorEntry>& entries) {
    for (WindowRecord& window : app.windows) {
        // The folder name sits near the end of the title, before the product name; a file
        // that happens to share a folder's name comes earlier.
        const std::vector<std::string> parts = TitleParts(window.title);
        for (size_t p = parts.size(); p-- > 0;) {
            const CursorEntry* found = nullptr;
            int matches = 0;
            for (const CursorEntry& entry : entries) {
                if (Names(parts[p], CursorRootName(entry))) {
                    found = &entry;
                    ++matches;
                }
            }
            if (matches == 0) continue;
            // Two open folders with the same name cannot be told apart from the title.
            if (matches == 1) {
                window.data["uri"] = found->uri;
                window.data["kind"] = found->workspace ? "workspace" : "folder";
                const std::string path = CursorUriToPath(found->uri);
                if (!path.empty()) window.data["path"] = path;
            }
            break;
        }
    }
}

void CursorAdapter::Capture(AppRecord& app) const {
    // Whatever the first Cursor process was started with (often one folder) says nothing
    // about the windows it has now.
    app.launch.args.clear();
    app.launch.droppedArgs = 0;

    wchar_t appData[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return;
    const std::wstring storage = std::wstring(appData) + L"\\" + ToWide(kDataFolder) +
                                 L"\\User\\globalStorage\\storage.json";
    Assign(app, ParseCursorWindows(ReadTextFile(storage)));
}

MatchOpinion CursorAdapter::Match(const AppRecord&, const WindowRecord& saved, const AppRecord&,
                                  const WindowRecord& live) const {
    const std::string savedUri = WindowUri(saved);
    const std::string liveUri = WindowUri(live);
    if (savedUri.empty() || liveUri.empty()) return {};
    if (ToLowerAscii(savedUri) == ToLowerAscii(liveUri)) return {false, kSameFolderBonus};
    return {true, 0};  // a window on another folder
}

LaunchPlan CursorAdapter::PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                                     const Probe& probe) const {
    LaunchPlan plan;
    if (app.elevated) {
        plan.refusal = "it runs as administrator";
        return plan;
    }
    if (app.exe.empty()) {
        plan.refusal = "its program could not be identified";
        return plan;
    }

    // Everything is closed and everything is wanted: let Cursor reopen its own windows, which
    // also brings back windows that have no folder.
    const bool everything = request.open.empty() && request.missing.size() == app.windows.size();
    if (everything) {
        const std::string settings = probe.readFile(probe.roamingAppData + "\\" + kDataFolder +
                                                    "\\User\\settings.json");
        if (CursorRestoresAllWindows(settings)) {
            LaunchStep step;
            step.exe = app.exe;
            plan.steps.push_back(std::move(step));
            return plan;
        }
    }

    // Otherwise each missing folder is opened by itself, in the running Cursor if there is one.
    for (const size_t w : request.missing) {
        const WindowRecord& window = app.windows[w];
        const std::string uri = WindowUri(window);
        if (uri.empty()) {
            plan.skipped[w] = "the folder it had open is not known";
            continue;
        }
        const bool workspace = window.data.value("kind", "") == "workspace";
        const std::string path = CursorUriToPath(uri);

        LaunchStep step;
        step.exe = app.exe;
        step.windows = {w};
        if (path.empty()) {
            // A remote folder: only its URI can name it.
            step.args = {"--new-window", workspace ? "--file-uri" : "--folder-uri", uri};
        } else if (workspace ? !probe.fileExists(path) : !probe.folderExists(path)) {
            plan.skipped[w] =
                std::string(workspace ? "its workspace file is gone (" : "its folder is gone (") +
                path + ")";
            continue;
        } else {
            step.args = {"--new-window", path};
        }
        plan.steps.push_back(std::move(step));
    }
    return plan;
}

}  // namespace reopener
