#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/geometry.h"

namespace reopener {

inline constexpr int kSnapshotSchema = 1;

// All strings in the model are UTF-8.

struct MonitorRecord {
    std::string id;      // stable device path from QueryDisplayConfig; survives reboots
    std::string device;  // GDI name such as \\.\DISPLAY1; can change between boots
    std::string name;    // friendly name, often empty for a laptop panel
    bool primary = false;
    Rect bounds;
    Rect work;
    int dpi = 96;

    bool operator==(const MonitorRecord&) const = default;
};

struct DesktopRecord {
    std::string guid;
    int index = 0;
    std::string name;

    bool operator==(const DesktopRecord&) const = default;
};

enum class ShowState { Normal, Minimized, Maximized };

struct WindowRecord {
    std::string title;
    std::string cls;
    ShowState show = ShowState::Normal;
    // A minimised window that returns to maximised when restored.
    bool restoreToMaximized = false;
    // Restored position in workspace coordinates, exactly as GetWindowPlacement reports it and
    // SetWindowPlacement expects it.
    Rect normalRect;
    // Screen rectangle of a window that is shown normally but does not sit at normalRect,
    // which is what a snapped window looks like.
    std::optional<Rect> snapRect;
    int monitor = -1;  // index into Snapshot::monitors
    int desktop = -1;  // index into Snapshot::desktops, -1 when unknown
    std::string desktopGuid;
    int z = 0;  // 0 is topmost
    bool foreground = false;
    std::uint64_t hwnd = 0;  // only meaningful in the session that captured it
    // App user model ID set on this window. One Chrome process holds windows of several
    // profiles, and this is what tells them apart.
    std::string aumid;
    // What the app's adapter recorded about this window (an Explorer window's folders, a
    // Cursor window's folder).
    nlohmann::ordered_json data = nlohmann::ordered_json::object();

    bool operator==(const WindowRecord&) const = default;
};

struct LaunchInfo {
    // False when the command line could not be read (elevated or protected process).
    bool known = false;
    std::vector<std::string> args;  // without argv[0], secrets removed
    int droppedArgs = 0;
    std::string cwd;

    bool operator==(const LaunchInfo&) const = default;
};

struct AppRecord {
    std::string adapter = "generic";
    std::string exe;
    std::string aumid;  // app user model ID, set for packaged apps
    LaunchInfo launch;
    bool elevated = false;
    std::uint32_t pid = 0;  // only meaningful in the session that captured it
    nlohmann::ordered_json adapterData = nlohmann::ordered_json::object();
    std::vector<WindowRecord> windows;

    bool operator==(const AppRecord&) const = default;
};

struct LogonSession {
    std::string id;
    std::string time;

    bool operator==(const LogonSession&) const = default;
};

struct Snapshot {
    int schema = kSnapshotSchema;
    std::string capturedAt;
    bool pending = false;
    LogonSession logonSession;
    int windowsBuild = 0;
    std::vector<MonitorRecord> monitors;
    std::vector<DesktopRecord> desktops;
    int currentDesktop = -1;
    std::vector<AppRecord> apps;

    size_t WindowCount() const;

    bool operator==(const Snapshot&) const = default;
};

const char* ShowStateName(ShowState state);

nlohmann::ordered_json ToJson(const Snapshot& snapshot);
// Throws std::runtime_error or nlohmann::json::exception on malformed input.
Snapshot SnapshotFromJson(const nlohmann::ordered_json& j);

// Writes to a temp file and swaps it in, so a crash never leaves a half-written snapshot.
bool SaveSnapshot(const std::filesystem::path& path, const Snapshot& snapshot, std::string* error);
std::optional<Snapshot> LoadSnapshot(const std::filesystem::path& path, std::string* error);

}  // namespace reopener
