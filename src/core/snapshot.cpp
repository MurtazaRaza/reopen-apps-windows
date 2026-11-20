#include "core/snapshot.h"

#include <windows.h>

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace reopener {

namespace {

using Json = nlohmann::ordered_json;

Json RectToJson(const Rect& r) { return Json::array({r.left, r.top, r.right, r.bottom}); }

Rect RectFromJson(const Json& j) {
    if (!j.is_array() || j.size() != 4) throw std::runtime_error("rectangle must be [l, t, r, b]");
    return Rect{j[0].get<int>(), j[1].get<int>(), j[2].get<int>(), j[3].get<int>()};
}

ShowState ShowStateFromName(const std::string& name) {
    if (name == "minimized") return ShowState::Minimized;
    if (name == "maximized") return ShowState::Maximized;
    if (name == "normal") return ShowState::Normal;
    throw std::runtime_error("unknown show state: " + name);
}

Json ToJson(const MonitorRecord& m) {
    return Json{{"id", m.id},
                {"device", m.device},
                {"name", m.name},
                {"primary", m.primary},
                {"bounds", RectToJson(m.bounds)},
                {"work", RectToJson(m.work)},
                {"dpi", m.dpi}};
}

MonitorRecord MonitorFromJson(const Json& j) {
    MonitorRecord m;
    m.id = j.value("id", "");
    m.device = j.value("device", "");
    m.name = j.value("name", "");
    m.primary = j.value("primary", false);
    m.bounds = RectFromJson(j.at("bounds"));
    m.work = RectFromJson(j.at("work"));
    m.dpi = j.value("dpi", 96);
    return m;
}

Json ToJson(const DesktopRecord& d) {
    return Json{{"guid", d.guid}, {"index", d.index}, {"name", d.name}};
}

DesktopRecord DesktopFromJson(const Json& j) {
    DesktopRecord d;
    d.guid = j.value("guid", "");
    d.index = j.value("index", 0);
    d.name = j.value("name", "");
    return d;
}

Json ToJson(const WindowRecord& w) {
    Json j{{"title", w.title},
           {"class", w.cls},
           {"show", ShowStateName(w.show)},
           {"restoreToMaximized", w.restoreToMaximized},
           {"normalRect", RectToJson(w.normalRect)},
           {"snapRect", w.snapRect ? RectToJson(*w.snapRect) : Json(nullptr)},
           {"monitor", w.monitor},
           {"desktop", w.desktop},
           {"desktopGuid", w.desktopGuid},
           {"z", w.z},
           {"foreground", w.foreground},
           {"hwnd", w.hwnd}};
    if (!w.aumid.empty()) j["aumid"] = w.aumid;
    if (!w.data.empty()) j["adapterData"] = w.data;
    return j;
}

WindowRecord WindowFromJson(const Json& j) {
    WindowRecord w;
    w.title = j.value("title", "");
    w.cls = j.value("class", "");
    w.show = ShowStateFromName(j.value("show", "normal"));
    w.restoreToMaximized = j.value("restoreToMaximized", false);
    w.normalRect = RectFromJson(j.at("normalRect"));
    if (auto it = j.find("snapRect"); it != j.end() && !it->is_null()) {
        w.snapRect = RectFromJson(*it);
    }
    w.monitor = j.value("monitor", -1);
    w.desktop = j.value("desktop", -1);
    w.desktopGuid = j.value("desktopGuid", "");
    w.z = j.value("z", 0);
    w.foreground = j.value("foreground", false);
    w.hwnd = j.value("hwnd", std::uint64_t{0});
    w.aumid = j.value("aumid", "");
    if (auto it = j.find("adapterData"); it != j.end() && it->is_object()) w.data = *it;
    return w;
}

Json ToJson(const AppRecord& a) {
    Json windows = Json::array();
    for (const WindowRecord& w : a.windows) windows.push_back(ToJson(w));

    return Json{{"adapter", a.adapter},
                {"exe", a.exe},
                {"aumid", a.aumid},
                {"launch",
                 Json{{"known", a.launch.known},
                      {"args", a.launch.args},
                      {"droppedArgs", a.launch.droppedArgs},
                      {"cwd", a.launch.cwd}}},
                {"elevated", a.elevated},
                {"pid", a.pid},
                {"adapterData", a.adapterData},
                {"windows", std::move(windows)}};
}

AppRecord AppFromJson(const Json& j) {
    AppRecord a;
    a.adapter = j.value("adapter", "generic");
    a.exe = j.value("exe", "");
    a.aumid = j.value("aumid", "");
    if (auto it = j.find("launch"); it != j.end() && it->is_object()) {
        a.launch.known = it->value("known", false);
        a.launch.args = it->value("args", std::vector<std::string>{});
        a.launch.droppedArgs = it->value("droppedArgs", 0);
        a.launch.cwd = it->value("cwd", "");
    }
    a.elevated = j.value("elevated", false);
    a.pid = j.value("pid", std::uint32_t{0});
    if (auto it = j.find("adapterData"); it != j.end() && it->is_object()) a.adapterData = *it;
    if (auto it = j.find("windows"); it != j.end()) {
        for (const Json& w : *it) a.windows.push_back(WindowFromJson(w));
    }
    return a;
}

}  // namespace

size_t Snapshot::WindowCount() const {
    size_t n = 0;
    for (const AppRecord& app : apps) n += app.windows.size();
    return n;
}

const char* ShowStateName(ShowState state) {
    switch (state) {
        case ShowState::Normal: return "normal";
        case ShowState::Minimized: return "minimized";
        case ShowState::Maximized: return "maximized";
    }
    return "normal";
}

nlohmann::ordered_json ToJson(const Snapshot& s) {
    Json monitors = Json::array();
    for (const MonitorRecord& m : s.monitors) monitors.push_back(ToJson(m));
    Json desktops = Json::array();
    for (const DesktopRecord& d : s.desktops) desktops.push_back(ToJson(d));
    Json apps = Json::array();
    for (const AppRecord& a : s.apps) apps.push_back(ToJson(a));

    return Json{{"schema", s.schema},
                {"capturedAt", s.capturedAt},
                {"pending", s.pending},
                {"logonSession", Json{{"id", s.logonSession.id}, {"time", s.logonSession.time}}},
                {"windowsBuild", s.windowsBuild},
                {"monitors", std::move(monitors)},
                {"desktops", std::move(desktops)},
                {"currentDesktop", s.currentDesktop},
                {"apps", std::move(apps)}};
}

Snapshot SnapshotFromJson(const nlohmann::ordered_json& j) {
    if (!j.is_object()) throw std::runtime_error("snapshot must be a JSON object");

    Snapshot s;
    s.schema = j.at("schema").get<int>();
    if (s.schema < 1 || s.schema > kSnapshotSchema) {
        throw std::runtime_error("unsupported snapshot schema " + std::to_string(s.schema));
    }
    s.capturedAt = j.value("capturedAt", "");
    s.pending = j.value("pending", false);
    if (auto it = j.find("logonSession"); it != j.end() && it->is_object()) {
        s.logonSession.id = it->value("id", "");
        s.logonSession.time = it->value("time", "");
    }
    s.windowsBuild = j.value("windowsBuild", 0);
    if (auto it = j.find("monitors"); it != j.end()) {
        for (const Json& m : *it) s.monitors.push_back(MonitorFromJson(m));
    }
    if (auto it = j.find("desktops"); it != j.end()) {
        for (const Json& d : *it) s.desktops.push_back(DesktopFromJson(d));
    }
    s.currentDesktop = j.value("currentDesktop", -1);
    if (auto it = j.find("apps"); it != j.end()) {
        for (const Json& a : *it) s.apps.push_back(AppFromJson(a));
    }
    return s;
}

bool SaveSnapshot(const std::filesystem::path& path, const Snapshot& snapshot,
                  std::string* error) {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return false;
    };

    std::string text;
    try {
        text = ToJson(snapshot).dump(2, ' ', false, Json::error_handler_t::replace);
        text.push_back('\n');
    } catch (const std::exception& e) {
        return fail(std::string("could not serialise snapshot: ") + e.what());
    }

    std::filesystem::path temp = path;
    temp += L".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return fail("could not open temp file for writing");
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) return fail("could not write temp file");
    }

    if (!MoveFileExW(temp.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        DeleteFileW(temp.c_str());
        return fail("could not replace snapshot file (error " + std::to_string(code) + ")");
    }
    return true;
}

std::optional<Snapshot> LoadSnapshot(const std::filesystem::path& path, std::string* error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error) *error = "no snapshot file";
        return std::nullopt;
    }
    std::stringstream buffer;
    buffer << in.rdbuf();

    try {
        return SnapshotFromJson(Json::parse(buffer.str()));
    } catch (const std::exception& e) {
        if (error) *error = std::string("snapshot file is not valid: ") + e.what();
        return std::nullopt;
    }
}

}  // namespace reopener
