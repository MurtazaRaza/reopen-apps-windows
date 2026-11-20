#include <doctest/doctest.h>

#include <windows.h>

#include <filesystem>
#include <fstream>

#include "core/snapshot.h"

using namespace reopener;

namespace {

Snapshot MakeSample() {
    Snapshot s;
    s.capturedAt = "2026-11-19T21:04:11Z";
    s.pending = true;
    s.logonSession = LogonSession{"0:0003e7a1", "2026-11-19T08:12:40Z"};
    s.windowsBuild = 26200;
    s.monitors.push_back(MonitorRecord{"\\\\?\\DISPLAY#ABC#1", "\\\\.\\DISPLAY1", "", true,
                                       Rect{0, 0, 2560, 1600}, Rect{0, 0, 2560, 1528}, 144});
    s.desktops.push_back(DesktopRecord{"{FCE9B2E5-9353-4584-8ED0-0824A1347A9C}", 0, ""});
    s.desktops.push_back(DesktopRecord{"{F5DC1B79-35CB-4596-B180-408A972082AD}", 1, "Unity"});
    s.currentDesktop = 1;

    AppRecord app;
    app.adapter = "generic";
    app.exe = "C:\\Program Files\\Unity\\Editor\\Unity.exe";
    app.launch.known = true;
    app.launch.args = {"-projectPath", "E:\\Projs\\Unity\\Example"};
    app.launch.droppedArgs = 2;
    app.launch.cwd = "E:\\Projs\\Unity\\Example";
    app.pid = 4242;
    app.adapterData["projectPath"] = "E:\\Projs\\Unity\\Example";

    WindowRecord maximized;
    maximized.title = "Example \u2014 SampleScene \u2014 Unity 6";
    maximized.cls = "UnityContainerWndClass";
    maximized.show = ShowState::Maximized;
    maximized.normalRect = Rect{120, 80, 2200, 1400};
    maximized.monitor = 0;
    maximized.desktop = 1;
    maximized.desktopGuid = "{F5DC1B79-35CB-4596-B180-408A972082AD}";
    maximized.z = 0;
    maximized.foreground = true;
    maximized.hwnd = 0x00000000001A0B2Cull;
    app.windows.push_back(maximized);

    WindowRecord snapped;
    snapped.aumid = "Chrome.UserData.Profile2";
    snapped.data["tabs"] = {"C:\\Users\\me\\Downloads", "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"};
    snapped.data["active"] = 1;
    snapped.title = "Console";
    snapped.cls = "UnityContainerWndClass";
    snapped.show = ShowState::Normal;
    snapped.normalRect = Rect{-200, 50, 600, 650};
    snapped.snapRect = Rect{0, 0, 1280, 1528};
    snapped.monitor = 0;
    snapped.desktop = 0;
    snapped.z = 1;
    app.windows.push_back(snapped);

    WindowRecord minimized;
    minimized.title = "Minimised";
    minimized.cls = "X";
    minimized.show = ShowState::Minimized;
    minimized.restoreToMaximized = true;
    minimized.normalRect = Rect{10, 10, 500, 400};
    minimized.z = 2;
    app.windows.push_back(minimized);

    s.apps.push_back(app);

    AppRecord elevated;
    elevated.exe = "C:\\Windows\\System32\\Taskmgr.exe";
    elevated.elevated = true;
    s.apps.push_back(elevated);
    return s;
}

std::filesystem::path TempFile(const wchar_t* name) {
    return std::filesystem::temp_directory_path() /
           (std::wstring(L"reopener_test_") + std::to_wstring(GetCurrentProcessId()) + L"_" + name);
}

}  // namespace

TEST_CASE("Snapshot survives a JSON round trip unchanged") {
    const Snapshot original = MakeSample();
    const Snapshot restored = SnapshotFromJson(ToJson(original));
    CHECK(restored == original);
    CHECK(restored.WindowCount() == 3);
}

TEST_CASE("Snapshot JSON uses the documented field names") {
    const auto j = ToJson(MakeSample());
    CHECK(j["schema"] == kSnapshotSchema);
    CHECK(j["monitors"][0]["bounds"] == nlohmann::ordered_json::array({0, 0, 2560, 1600}));

    const auto& window = j["apps"][0]["windows"];
    CHECK(window[0]["show"] == "maximized");
    CHECK(window[0]["snapRect"].is_null());
    CHECK(window[1]["snapRect"] == nlohmann::ordered_json::array({0, 0, 1280, 1528}));
    CHECK(window[2]["show"] == "minimized");
    CHECK(window[2]["restoreToMaximized"] == true);
    CHECK(j["apps"][0]["launch"]["args"][0] == "-projectPath");
}

TEST_CASE("SnapshotFromJson rejects input it cannot trust") {
    using Json = nlohmann::ordered_json;

    SUBCASE("not an object") { CHECK_THROWS(SnapshotFromJson(Json::array())); }
    SUBCASE("missing schema") { CHECK_THROWS(SnapshotFromJson(Json::object())); }
    SUBCASE("schema from a newer version") {
        Json j = ToJson(MakeSample());
        j["schema"] = kSnapshotSchema + 1;
        CHECK_THROWS(SnapshotFromJson(j));
    }
    SUBCASE("malformed rectangle") {
        Json j = ToJson(MakeSample());
        j["apps"][0]["windows"][0]["normalRect"] = Json::array({1, 2, 3});
        CHECK_THROWS(SnapshotFromJson(j));
    }
    SUBCASE("unknown show state") {
        Json j = ToJson(MakeSample());
        j["apps"][0]["windows"][0]["show"] = "sideways";
        CHECK_THROWS(SnapshotFromJson(j));
    }
}

TEST_CASE("SnapshotFromJson tolerates missing optional fields") {
    using Json = nlohmann::ordered_json;
    const Json minimal = {
        {"schema", 1},
        {"apps", Json::array({Json{{"exe", "a.exe"},
                                   {"windows", Json::array({Json{{"normalRect", {0, 0, 10, 10}}}})}}})},
    };
    const Snapshot s = SnapshotFromJson(minimal);
    REQUIRE(s.apps.size() == 1);
    CHECK(s.apps[0].adapter == "generic");
    CHECK_FALSE(s.apps[0].launch.known);
    REQUIRE(s.apps[0].windows.size() == 1);
    CHECK(s.apps[0].windows[0].show == ShowState::Normal);
    CHECK(s.apps[0].windows[0].desktop == -1);
    CHECK_FALSE(s.pending);
}

TEST_CASE("SaveSnapshot and LoadSnapshot round trip through a file") {
    const std::filesystem::path path = TempFile(L"roundtrip.json");
    const Snapshot original = MakeSample();

    std::string error;
    REQUIRE_MESSAGE(SaveSnapshot(path, original, &error), error);
    CHECK_FALSE(std::filesystem::exists(path.wstring() + L".tmp"));

    const auto loaded = LoadSnapshot(path, &error);
    REQUIRE_MESSAGE(loaded.has_value(), error);
    CHECK(*loaded == original);

    // Saving again replaces the existing file.
    Snapshot changed = original;
    changed.pending = false;
    REQUIRE(SaveSnapshot(path, changed, &error));
    CHECK(LoadSnapshot(path, &error)->pending == false);

    std::filesystem::remove(path);
}

TEST_CASE("LoadSnapshot reports missing and corrupt files") {
    std::string error;
    CHECK_FALSE(LoadSnapshot(TempFile(L"does_not_exist.json"), &error).has_value());
    CHECK_FALSE(error.empty());

    const std::filesystem::path path = TempFile(L"corrupt.json");
    {
        std::ofstream out(path, std::ios::binary);
        out << "{ \"schema\": 1, \"apps\": [ ";
    }
    error.clear();
    CHECK_FALSE(LoadSnapshot(path, &error).has_value());
    CHECK_FALSE(error.empty());
    std::filesystem::remove(path);
}
