#include <doctest/doctest.h>

#include <cstdio>
#include <filesystem>
#include <map>
#include <set>

#include "core/config.h"

#include "adapters/chrome_adapter.h"
#include "adapters/cursor_adapter.h"
#include "adapters/explorer_adapter.h"
#include "adapters/unity_adapter.h"
#include "restore/matcher.h"

using namespace reopener;

namespace {

using Indexes = std::vector<size_t>;
using Args = std::vector<std::string>;

// A machine where exactly these folders and files exist.
Probe ProbeWith(std::set<std::string> folders, std::map<std::string, std::string> files = {}) {
    Probe probe;
    probe.folderExists = [folders = std::move(folders)](const std::string& path) {
        return folders.contains(path);
    };
    probe.fileExists = [files](const std::string& path) { return files.contains(path); };
    probe.readFile = [files](const std::string& path) {
        const auto found = files.find(path);
        return found == files.end() ? std::string() : found->second;
    };
    probe.localAppData = "C:\\Users\\me\\AppData\\Local";
    probe.roamingAppData = "C:\\Users\\me\\AppData\\Roaming";
    return probe;
}

WindowRecord Window(std::string title, std::string cls, std::uint64_t hwnd = 0) {
    WindowRecord w;
    w.title = std::move(title);
    w.cls = std::move(cls);
    w.hwnd = hwnd;
    w.normalRect = Rect{0, 0, 800, 600};
    return w;
}

LaunchRequest Request(Indexes missing, Indexes open = {}) {
    LaunchRequest request;
    request.missing = std::move(missing);
    request.open = std::move(open);
    return request;
}

// saved (app, window) -> live (app, window)
using Pairing = std::map<std::pair<size_t, size_t>, std::pair<size_t, size_t>>;

Pairing Pair(const Snapshot& saved, const Snapshot& live) {
    Pairing result;
    for (const WindowMatch& m : MatchWindows(saved, live)) {
        result[{m.savedApp, m.savedWindow}] = {m.liveApp, m.liveWindow};
    }
    return result;
}

// ---------------------------------------------------------------------------------------------

constexpr char kExplorer[] = "C:\\Windows\\explorer.exe";
constexpr char kThisPc[] = "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}";

WindowRecord Folder(std::vector<std::string> tabs, int active = 0, std::uint64_t hwnd = 0) {
    WindowRecord w = Window("x - File Explorer", "CabinetWClass", hwnd);
    ExplorerAdapter::Record(w, ExplorerTabs{std::move(tabs), active});
    return w;
}

AppRecord Explorer(std::vector<WindowRecord> windows) {
    AppRecord app;
    app.exe = kExplorer;
    app.windows = std::move(windows);
    return app;
}

Snapshot Of(std::vector<AppRecord> apps) {
    Snapshot s;
    s.apps = std::move(apps);
    return s;
}

}  // namespace

TEST_CASE("an Explorer window is known by its active tab's folder") {
    CHECK(ExplorerFolder(Folder({"C:\\a", "D:\\b"}, 1)) == "D:\\b");
    CHECK(ExplorerFolder(Folder({"C:\\a", "D:\\b"}, -1)) == "C:\\a");  // unknown: the first
    CHECK(ExplorerFolder(Folder({"C:\\a"}, 7)) == "C:\\a");
    CHECK(ExplorerFolder(Window("Run", "#32770")).empty());
}

TEST_CASE("Explorer opens one window per missing folder") {
    const AppRecord app = Explorer({Folder({"C:\\Work"}), Folder({"E:\\Projs\\Cpp"}), Folder({kThisPc})});
    const LaunchPlan plan = ExplorerAdapter().PlanLaunch(
        app, Request({0, 2}, {1}), ProbeWith({"C:\\Work", kThisPc}));

    // Running with another window open is no obstacle.
    REQUIRE(plan.steps.size() == 2);
    CHECK(plan.steps[0].exe == kExplorer);
    CHECK(plan.steps[0].args == Args{"C:\\Work"});
    CHECK(plan.steps[0].windows == Indexes{0});
    CHECK(plan.steps[1].args == Args{kThisPc});
    CHECK(plan.steps[1].windows == Indexes{2});
    CHECK(plan.skipped.empty());
    CHECK(plan.notes.empty());
}

TEST_CASE("Explorer does not open a folder that is not there") {
    // Opening a missing path would show the default folder instead.
    const AppRecord app = Explorer({Folder({"Z:\\Share\\Docs"}), Folder({"C:\\Work"})});
    const LaunchPlan plan =
        ExplorerAdapter().PlanLaunch(app, Request({0, 1}), ProbeWith({"C:\\Work"}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].windows == Indexes{1});
    REQUIRE(plan.skipped.contains(0));
    CHECK(plan.skipped.at(0).find("Z:\\Share\\Docs") != std::string::npos);
}

TEST_CASE("Explorer reopens the active tab and says the others are lost") {
    const AppRecord app = Explorer({Folder({"C:\\a", "C:\\b", "C:\\c"}, 1)});
    const LaunchPlan plan = ExplorerAdapter().PlanLaunch(app, Request({0}), ProbeWith({"C:\\b"}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].args == Args{"C:\\b"});
    REQUIRE(plan.notes.contains(0));
    CHECK(plan.notes.at(0) == "2 other tabs were not reopened");
}

TEST_CASE("with explorerTabs, the other tabs come first and the one that was showing last") {
    const auto exists = [](const std::string& f) { return f != "C:\\gone"; };
    CHECK(ExplorerTabPlan(Folder({"C:\\a", "C:\\b", "C:\\c"}, 1), exists) ==
          Args{"C:\\a", "C:\\c", "C:\\b"});
    CHECK(ExplorerTabPlan(Folder({"C:\\a", "C:\\b"}, 1), exists) == Args{"C:\\a", "C:\\b"});
    CHECK(ExplorerTabPlan(Folder({"C:\\a", "C:\\gone", "C:\\c"}, 0), exists) == Args{"C:\\c", "C:\\a"});
    CHECK(ExplorerTabPlan(Folder({"C:\\a", "C:\\gone"}, 0), exists).empty());  // nothing to add
    CHECK(ExplorerTabPlan(Folder({"C:\\a"}, 0), exists).empty());
    CHECK(ExplorerTabPlan(Folder({"C:\\a", "C:\\b"}, -1), exists) == Args{"C:\\b", "C:\\a"});

    // The notes then say what differs.
    {
        std::FILE* file = nullptr;
        REQUIRE(_wfopen_s(&file, ConfigPath().c_str(), L"wb") == 0);
        std::fputs("{ \"explorerTabs\": true }", file);
        std::fclose(file);
        REQUIRE(ReloadConfig().empty());
    }
    const AppRecord app = Explorer({Folder({"C:\\a", "C:\\b", "C:\\c"}, 2), Folder({"C:\\a", "C:\\b"}, 0),
                                    Folder({"C:\\a", "C:\\gone", "C:\\c"}, 2)});
    const LaunchPlan plan = ExplorerAdapter().PlanLaunch(
        app, Request({0, 1, 2}), ProbeWith({"C:\\a", "C:\\b", "C:\\c"}));
    CHECK(!plan.notes.contains(0));  // all back, and the one showing was the last already
    CHECK(plan.notes.at(1) == "the tab that was showing is now the last");
    CHECK(plan.notes.at(2) == "1 tab not reopened: its folder is gone");
    std::filesystem::remove(ConfigPath());
    ReloadConfig();
}

TEST_CASE("Explorer windows without a recorded folder are skipped with a reason") {
    const AppRecord app = Explorer({Window("x - File Explorer", "CabinetWClass"),
                                    Window("Copying", "OperationStatusWindow")});
    const LaunchPlan plan = ExplorerAdapter().PlanLaunch(app, Request({0, 1}), ProbeWith({}));
    CHECK(plan.steps.empty());
    CHECK(plan.refusal.empty());
    CHECK(plan.skipped.size() == 2);
    CHECK(plan.skipped.at(0) != plan.skipped.at(1));
}

TEST_CASE("Explorer windows are paired by folder, not by whichever is open") {
    const Snapshot saved = Of({Explorer({Folder({"C:\\Work"}), Folder({"E:\\Cpp"})})});

    // Only another folder is open: neither saved window is.
    CHECK(Pair(saved, Of({Explorer({Folder({"D:\\Other"})})})).empty());

    // The second saved window is open, under any case and slash.
    const Pairing one = Pair(saved, Of({Explorer({Folder({"D:\\Other"}), Folder({"e:/cpp/"})})}));
    REQUIRE(one.size() == 1);
    CHECK(one.at({0, 1}) == std::pair<size_t, size_t>{0, 1});

    // A window that has not reported its folder yet may be either.
    const Pairing fresh = Pair(saved, Of({Explorer({Window("File Explorer", "CabinetWClass")})}));
    CHECK(fresh.size() == 1);
}

TEST_CASE("an Explorer window that was navigated away is still the same window") {
    Snapshot saved = Of({Explorer({Folder({"C:\\Work"}, 0, 0x100)})});
    Snapshot live = Of({Explorer({Folder({"D:\\Elsewhere"}, 0, 0x100)})});
    saved.logonSession.id = live.logonSession.id = "0x1";
    saved.apps[0].pid = live.apps[0].pid = 42;
    CHECK(Pair(saved, live).size() == 1);

    // After a reboot the same handle value means nothing.
    live.logonSession.id = "0x2";
    CHECK(Pair(saved, live).empty());
}

// ---------------------------------------------------------------------------------------------

namespace {

constexpr char kEditor[] = "C:\\Unity\\6000.5.1f1\\Editor\\Unity.exe";

AppRecord Editor(Args args, std::string cwd = {}) {
    AppRecord app;
    app.exe = kEditor;
    app.launch.known = true;
    app.launch.args = std::move(args);
    app.launch.cwd = std::move(cwd);
    app.windows = {Window("proj - Scene - Unity 6", "UnityContainerWndClass")};
    return app;
}

AppRecord EditorOn(const std::string& project) {
    AppRecord app = Editor({"-projectpath", project});
    UnityAdapter::Strip(app, false);
    return app;
}

}  // namespace

TEST_CASE("Unity capture keeps the project and nothing else") {
    AppRecord app = Editor({"-projectpath", "E:\\Projs\\Unity\\manic-taxi", "-useHub", "-hubIPC",
                            "-cloudEnvironment", "production", "-licensingIpc", "LicenseClient-me"},
                           "E:\\Projs\\Unity\\manic-taxi");
    UnityAdapter::Strip(app, true);
    CHECK(app.launch.args == Args{"-projectPath", "E:\\Projs\\Unity\\manic-taxi"});
    CHECK(UnityProject(app) == "E:\\Projs\\Unity\\manic-taxi");

    // Nothing of the Hub's survives in what is written to disk.
    Snapshot snapshot;
    snapshot.apps = {app};
    const std::string text = ToJson(snapshot).dump();
    CHECK(text.find("licens") == std::string::npos);
    CHECK(text.find("hubIPC") == std::string::npos);
    CHECK(text.find("cloudEnvironment") == std::string::npos);
}

TEST_CASE("Unity capture falls back to the working folder when it is a project") {
    AppRecord app = Editor({"-someSwitch"}, "E:\\Projs\\Unity\\thing");
    UnityAdapter::Strip(app, true);
    CHECK(UnityProject(app) == "E:\\Projs\\Unity\\thing");

    AppRecord unknown = Editor({"-someSwitch"}, "C:\\Windows\\System32");
    UnityAdapter::Strip(unknown, false);
    CHECK(UnityProject(unknown).empty());
    CHECK(unknown.launch.args.empty());
}

TEST_CASE("Unity is started with only its project") {
    const AppRecord app = EditorOn("E:\\P\\taxi");
    const LaunchPlan plan =
        UnityAdapter().PlanLaunch(app, Request({0}), ProbeWith({"E:\\P\\taxi"}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].exe == kEditor);
    CHECK(plan.steps[0].args == Args{"-projectPath", "E:\\P\\taxi"});
    CHECK(UnityAdapter().GetTimeouts(app).appearMs == 600000);
}

TEST_CASE("Unity is not started without a project, or a second time") {
    LaunchPlan plan = UnityAdapter().PlanLaunch(EditorOn("E:\\P\\gone"), Request({0}), ProbeWith({}));
    CHECK(plan.steps.empty());
    CHECK(plan.refusal.find("E:\\P\\gone") != std::string::npos);

    AppRecord unknown = Editor({});
    UnityAdapter::Strip(unknown, false);
    plan = UnityAdapter().PlanLaunch(unknown, Request({0}), ProbeWith({}));
    CHECK(plan.steps.empty());
    CHECK(!plan.refusal.empty());

    AppRecord twoWindows = EditorOn("E:\\P\\taxi");
    twoWindows.windows.push_back(Window("Build Settings", "UnityContainerWndClass"));
    plan = UnityAdapter().PlanLaunch(twoWindows, Request({1}, {0}), ProbeWith({"E:\\P\\taxi"}));
    CHECK(plan.steps.empty());
    CHECK(plan.refusal.empty());
}

TEST_CASE("an editor on another project is not taken for the saved one") {
    // The case the generic rule got wrong: project B open, project A saved.
    const Snapshot saved = Of({EditorOn("E:\\P\\A")});
    CHECK(Pair(saved, Of({EditorOn("E:\\P\\B")})).empty());
    CHECK(Pair(saved, Of({EditorOn("e:/p/a/")})).size() == 1);

    // Two saved editors find their own, whatever order the live ones come in.
    const Snapshot both = Of({EditorOn("E:\\P\\A"), EditorOn("E:\\P\\B")});
    const Pairing pairs = Pair(both, Of({EditorOn("E:\\P\\B"), EditorOn("E:\\P\\A")}));
    REQUIRE(pairs.size() == 2);
    CHECK(pairs.at({0, 0}) == std::pair<size_t, size_t>{1, 0});
    CHECK(pairs.at({1, 0}) == std::pair<size_t, size_t>{0, 0});
}

// ---------------------------------------------------------------------------------------------

namespace {

constexpr char kCursor[] = "C:\\Program Files\\cursor\\Cursor.exe";
constexpr char kSettings[] = "C:\\Users\\me\\AppData\\Roaming\\Cursor\\User\\settings.json";

// The shape Cursor writes, cut down from a real file.
constexpr char kStorage[] = R"({
  "telemetry.machineId": "x",
  "windowsState": {
    "lastActiveWindow": {
      "folder": "file:///e%3A/Projs/Unity/delivery-network-2",
      "uiState": { "mode": 1, "x": 80, "y": 50, "width": 1280, "height": 800 }
    },
    "openedWindows": [
      { "folder": "file:///e%3A/Projs/Automation/smart-refactor-and-converter", "uiState": {} },
      { "folder": "file:///e%3A/Projs/Unity/manic-taxi", "uiState": {} },
      { "folder": "file:///e%3A/Projs/Unity/delivery-network-2", "uiState": {} },
      { "workspace": { "id": "abc", "configPath": "file:///c%3A/Work/My%20Team.code-workspace" } },
      { "folder": "vscode-remote://wsl%2Bubuntu/home/me/api" },
      { "backupPath": "C:\\Backups\\1" }
    ]
  }
})";

AppRecord Cursor(std::vector<std::string> titles) {
    AppRecord app;
    app.exe = kCursor;
    app.launch.known = true;
    for (std::string& title : titles) {
        app.windows.push_back(Window(std::move(title), "Chrome_WidgetWin_1"));
    }
    CursorAdapter::Assign(app, ParseCursorWindows(kStorage));
    return app;
}

}  // namespace

TEST_CASE("Cursor's window list is read from storage.json") {
    const std::vector<CursorEntry> entries = ParseCursorWindows(kStorage);
    REQUIRE(entries.size() == 5);  // the last active window is one of the opened ones
    CHECK(entries[0].uri == "file:///e%3A/Projs/Automation/smart-refactor-and-converter");
    CHECK(!entries[0].workspace);
    CHECK(entries[3].workspace);
    CHECK(entries[3].uri == "file:///c%3A/Work/My%20Team.code-workspace");

    CHECK(ParseCursorWindows("").empty());
    CHECK(ParseCursorWindows("not json").empty());
    CHECK(ParseCursorWindows(R"({"windowsState": 3})").empty());
}

TEST_CASE("Cursor URIs become paths and title names") {
    CHECK(CursorUriToPath("file:///e%3A/Projs/Unity/manic-taxi") == "E:\\Projs\\Unity\\manic-taxi");
    CHECK(CursorUriToPath("file:///c%3A/Work/My%20Team.code-workspace") ==
          "C:\\Work\\My Team.code-workspace");
    CHECK(CursorUriToPath("file://server/share/proj") == "\\\\server\\share\\proj");
    CHECK(CursorUriToPath("vscode-remote://wsl%2Bubuntu/home/me/api").empty());
    CHECK(CursorUriToPath("").empty());

    CHECK(CursorRootName({"file:///e%3A/Projs/Unity/manic-taxi", false}) == "manic-taxi");
    CHECK(CursorRootName({"file:///c%3A/Work/My%20Team.code-workspace", true}) ==
          "My Team (Workspace)");
    CHECK(CursorRootName({"vscode-remote://wsl%2Bubuntu/home/me/api", false}) == "api");
}

TEST_CASE("Cursor windows get the folder their title names") {
    const AppRecord app = Cursor({
        "Claude Code - delivery-network-2 - Cursor",
        "manic-taxi - Cursor",
        "notes.md - My Team (Workspace) - Cursor",
        "main.py - api [WSL: Ubuntu] - Cursor",
        "Welcome - Cursor",
        // A file named like another open folder: the folder name is the later piece.
        "manic-taxi - smart-refactor-and-converter - Cursor",
    });
    CHECK(app.windows[0].data.value("path", "") == "E:\\Projs\\Unity\\delivery-network-2");
    CHECK(app.windows[0].data.value("kind", "") == "folder");
    CHECK(app.windows[1].data.value("path", "") == "E:\\Projs\\Unity\\manic-taxi");
    CHECK(app.windows[2].data.value("kind", "") == "workspace");
    CHECK(app.windows[2].data.value("path", "") == "C:\\Work\\My Team.code-workspace");
    CHECK(app.windows[3].data.value("uri", "") == "vscode-remote://wsl%2Bubuntu/home/me/api");
    CHECK(!app.windows[3].data.contains("path"));
    CHECK(app.windows[4].data.empty());
    CHECK(app.windows[5].data.value("path", "") ==
          "E:\\Projs\\Automation\\smart-refactor-and-converter");
}

TEST_CASE("two Cursor folders with the same name are left unassigned") {
    AppRecord app;
    app.exe = kCursor;
    app.windows = {Window("a.txt - site - Cursor", "Chrome_WidgetWin_1")};
    CursorAdapter::Assign(app, {{"file:///c%3A/one/site", false}, {"file:///c%3A/two/site", false}});
    CHECK(app.windows[0].data.empty());
}

TEST_CASE("the Cursor setting that decides whether it reopens its windows") {
    CHECK(CursorRestoresAllWindows(""));
    CHECK(CursorRestoresAllWindows(R"({ "editor.fontSize": 14 })"));
    CHECK(CursorRestoresAllWindows(R"({ "window.restoreWindows": "all" })"));
    CHECK(CursorRestoresAllWindows(R"({ "window.restoreWindows" : "preserve", })"));
    CHECK(!CursorRestoresAllWindows(R"({ "window.restoreWindows": "none" })"));
    CHECK(!CursorRestoresAllWindows(R"({ "window.restoreWindows": "one" })"));
    CHECK(!CursorRestoresAllWindows("{\n  // comment\n  \"window.restoreWindows\": \"folders\"\n}"));
    // A commented-out line is not a setting.
    CHECK(CursorRestoresAllWindows("{\n  // \"window.restoreWindows\": \"none\",\n}"));
}

TEST_CASE("a closed Cursor is started once and reopens its own windows") {
    const AppRecord app = Cursor({"a - manic-taxi - Cursor", "b - delivery-network-2 - Cursor"});
    const LaunchPlan plan = CursorAdapter().PlanLaunch(app, Request({0, 1}), ProbeWith({}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].exe == kCursor);
    CHECK(plan.steps[0].args.empty());
    CHECK(plan.steps[0].windows.empty());
    CHECK(plan.skipped.empty());
}

TEST_CASE("Cursor folders are opened one by one when it will not reopen them itself") {
    const AppRecord app = Cursor({"a - manic-taxi - Cursor", "b - delivery-network-2 - Cursor",
                                  "notes.md - My Team (Workspace) - Cursor",
                                  "main.py - api [WSL: Ubuntu] - Cursor", "Welcome - Cursor"});
    // One folder and the workspace file exist; the setting says not to reopen windows.
    const Probe probe = ProbeWith({"E:\\Projs\\Unity\\manic-taxi"},
                                  {{"C:\\Work\\My Team.code-workspace", "{}"},
                                   {kSettings, R"({"window.restoreWindows": "none"})"}});

    LaunchPlan plan = CursorAdapter().PlanLaunch(app, Request({0, 1, 2, 3, 4}), probe);
    REQUIRE(plan.steps.size() == 3);
    CHECK(plan.steps[0].args == Args{"--new-window", "E:\\Projs\\Unity\\manic-taxi"});
    CHECK(plan.steps[0].windows == Indexes{0});
    CHECK(plan.steps[1].args == Args{"--new-window", "C:\\Work\\My Team.code-workspace"});
    CHECK(plan.steps[2].args ==
          Args{"--new-window", "--folder-uri", "vscode-remote://wsl%2Bubuntu/home/me/api"});
    CHECK(plan.skipped.at(1).find("delivery-network-2") != std::string::npos);  // folder gone
    CHECK(plan.skipped.contains(4));  // no folder known

    // A running Cursor is asked only for what is missing.
    plan = CursorAdapter().PlanLaunch(app, Request({0}, {1}), probe);
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].args == Args{"--new-window", "E:\\Projs\\Unity\\manic-taxi"});

    // So is a closed one when only some windows are wanted.
    plan = CursorAdapter().PlanLaunch(app, Request({0}), probe);
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].windows == Indexes{0});
}

TEST_CASE("a Cursor window on another folder is not taken for the saved one") {
    const Snapshot saved = Of({Cursor({"a - manic-taxi - Cursor"})});
    CHECK(Pair(saved, Of({Cursor({"b - delivery-network-2 - Cursor"})})).empty());
    CHECK(Pair(saved, Of({Cursor({"other file - manic-taxi - Cursor"})})).size() == 1);
    // A window whose folder is not known yet may be it.
    CHECK(Pair(saved, Of({Cursor({"Welcome - Cursor"})})).size() == 1);
}

// ---------------------------------------------------------------------------------------------

namespace {

constexpr char kChrome[] = "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe";
constexpr char kLocalState[] =
    R"({"profile": {"info_cache": {"Default": {"name": "Me"}, "Profile 1": {}, "Profile 2": {},
        "Work Stuff": {}}}})";

AppRecord Chrome(std::vector<std::pair<std::string, std::string>> titleAndId, Args args = {}) {
    AppRecord app;
    app.exe = kChrome;
    app.launch.known = true;
    app.launch.args = std::move(args);
    for (auto& [title, id] : titleAndId) {
        WindowRecord w = Window(std::move(title), "Chrome_WidgetWin_1");
        w.aumid = std::move(id);
        app.windows.push_back(std::move(w));
    }
    ChromeAdapter().Capture(app);
    return app;
}

}  // namespace

TEST_CASE("a Chrome window ID names its profile folder") {
    CHECK(ChromeProfileFolder("Chrome", kLocalState) == "Default");
    CHECK(ChromeProfileFolder("Chrome.UserData.Profile1", kLocalState) == "Profile 1");
    CHECK(ChromeProfileFolder("Chrome.UserData.Profile2", kLocalState) == "Profile 2");
    CHECK(ChromeProfileFolder("Chrome.UserData.WorkStuff", kLocalState) == "Work Stuff");
    CHECK(ChromeProfileFolder("Chrome.scratch.Default", kLocalState) == "Default");

    // Without the list, the names Chrome gives profiles can still be undone.
    CHECK(ChromeProfileFolder("Chrome.UserData.Profile12", "") == "Profile 12");
    CHECK(ChromeProfileFolder("Chrome.UserData.Default", "garbage") == "Default");
    CHECK(ChromeProfileFolder("Chrome.UserData.WorkStuff", "").empty());
    CHECK(ChromeProfileFolder("", kLocalState).empty());
}

TEST_CASE("Chrome capture keeps only a non-standard profile location") {
    const AppRecord plain = Chrome({{"a", "Chrome"}}, {"--source-shortcut-location=taskbar", "--flag"});
    CHECK(plain.launch.args.empty());

    const AppRecord custom =
        Chrome({{"a", "Chrome.scratch.Default"}}, {"--no-first-run", "--user-data-dir=D:\\scratch"});
    CHECK(custom.launch.args == Args{"--user-data-dir=D:\\scratch"});
}

TEST_CASE("whether Chrome shows its profile picker at start-up") {
    CHECK(ChromeShowsPickerAtStartup(kLocalState));  // several profiles, setting never touched
    CHECK(ChromeShowsPickerAtStartup(
        R"({"profile": {"show_picker_on_startup": true, "info_cache": {"Default": {}, "Profile 1": {}}}})"));
    CHECK(!ChromeShowsPickerAtStartup(
        R"({"profile": {"show_picker_on_startup": false, "info_cache": {"Default": {}, "Profile 1": {}}}})"));
    CHECK(!ChromeShowsPickerAtStartup(R"({"profile": {"info_cache": {"Default": {}}}})"));
    CHECK(!ChromeShowsPickerAtStartup(""));
}

namespace {

constexpr char kLocalStatePath[] =
    "C:\\Users\\me\\AppData\\Local\\Google\\Chrome\\User Data\\Local State";
constexpr char kNoPicker[] =
    R"({"profile": {"show_picker_on_startup": false,
        "info_cache": {"Default": {}, "Profile 1": {}, "Profile 2": {}}}})";

}  // namespace

TEST_CASE("a closed Chrome with one profile's windows is started on that profile") {
    const AppRecord app = Chrome({{"Feed", "Chrome.UserData.Profile1"}, {"Mail", "Chrome.UserData.Profile1"}});
    const LaunchPlan plan = ChromeAdapter().PlanLaunch(
        app, Request({0, 1}), ProbeWith({}, {{kLocalStatePath, kLocalState}}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].exe == kChrome);
    CHECK(plan.steps[0].args == Args{"--profile-directory=Profile 1", "--restore-last-session"});
    CHECK(plan.steps[0].windows == Indexes{0, 1});

    // A Chrome running from its own data folder is started on that folder.
    const AppRecord custom = Chrome({{"a", "Chrome.scratch.Default"}}, {"--user-data-dir=D:\\scratch"});
    const LaunchPlan customPlan = ChromeAdapter().PlanLaunch(
        custom, Request({0}), ProbeWith({}, {{"D:\\scratch\\Local State", kLocalState}}));
    REQUIRE(customPlan.steps.size() == 1);
    CHECK(customPlan.steps[0].args == Args{"--user-data-dir=D:\\scratch", "--profile-directory=Default",
                                           "--restore-last-session"});

    // A profile that cannot be named: the best left is a plain start.
    const AppRecord odd = Chrome({{"Feed", "Chrome.UserData.OddName"}});
    const LaunchPlan oddPlan = ChromeAdapter().PlanLaunch(odd, Request({0}), ProbeWith({}));
    REQUIRE(oddPlan.steps.size() == 1);
    CHECK(oddPlan.steps[0].args == Args{"--restore-last-session"});
}

TEST_CASE("a closed Chrome with several profiles is started once, with no profile named") {
    const AppRecord app = Chrome({{"Feed", "Chrome.UserData.Profile1"},
                                  {"Docs", "Chrome.UserData.Profile2"},
                                  {"Mail", "Chrome.UserData.Profile1"}});
    // One start brings every profile back, and a second start could not: a profile opened in
    // a running Chrome gets a New Tab window.
    const LaunchPlan plan = ChromeAdapter().PlanLaunch(
        app, Request({0, 1, 2}), ProbeWith({}, {{kLocalStatePath, kNoPicker}}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].args == Args{"--restore-last-session"});
    CHECK(plan.steps[0].windows == Indexes{0, 1, 2});
    CHECK(plan.skipped.empty());
}

TEST_CASE("with the profile picker on, only the profile with the most windows comes back") {
    const AppRecord app = Chrome({{"Feed", "Chrome.UserData.Profile1"},
                                  {"Docs", "Chrome.UserData.Profile2"},
                                  {"Mail", "Chrome.UserData.Profile1"}});
    const LaunchPlan plan = ChromeAdapter().PlanLaunch(
        app, Request({0, 1, 2}), ProbeWith({}, {{kLocalStatePath, kLocalState}}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].args == Args{"--profile-directory=Profile 1", "--restore-last-session"});
    CHECK(plan.steps[0].windows == Indexes{0, 2});
    REQUIRE(plan.skipped.size() == 1);
    CHECK(plan.skipped.at(1).find("profile picker") != std::string::npos);
}

TEST_CASE("a running Chrome is not asked for windows it has closed") {
    const AppRecord app = Chrome({{"Feed", "Chrome.UserData.Profile1"},
                                  {"Docs", "Chrome.UserData.Profile2"},
                                  {"Mail", "Chrome.UserData.Profile1"}});
    // Not even for a profile with no window open: it would get a New Tab window.
    const LaunchPlan plan = ChromeAdapter().PlanLaunch(
        app, Request({1, 2}, {0}), ProbeWith({}, {{kLocalStatePath, kNoPicker}}));
    CHECK(plan.steps.empty());
    CHECK(plan.refusal.empty());
    CHECK(plan.skipped.size() == 2);
}

TEST_CASE("installed web app windows are not expected back") {
    const AppRecord app = Chrome({{"Feed", "Chrome"}, {"Notes app", "Chrome._crx_abcdef.UserData.Default"}});
    const LaunchPlan plan = ChromeAdapter().PlanLaunch(app, Request({0, 1}), ProbeWith({}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].windows == Indexes{0});
    CHECK(plan.skipped.contains(1));
}

TEST_CASE("Chrome windows of different profiles are never paired") {
    const Snapshot saved = Of({Chrome({{"Feed", "Chrome.UserData.Profile1"}})});
    CHECK(Pair(saved, Of({Chrome({{"Feed", "Chrome.UserData.Profile2"}})})).empty());
    CHECK(Pair(saved, Of({Chrome({{"Something else", "chrome.userdata.profile1"}})})).size() == 1);
    // A second Chrome running from its own data folder is someone else's windows.
    CHECK(Pair(saved, Of({Chrome({{"Feed", "Chrome.scratch.Default"}})})).empty());
}
