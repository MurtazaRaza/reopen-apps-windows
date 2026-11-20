#include <doctest/doctest.h>

#include <set>

#include "shell/preview.h"
#include "shell/tray_icon.h"

using namespace reopener;

namespace {

Probe ProbeWithFolders(std::set<std::string> folders) {
    Probe probe;
    probe.fileExists = [](const std::string&) { return true; };
    probe.folderExists = [folders = std::move(folders)](const std::string& f) { return folders.contains(f); };
    probe.readFile = [](const std::string&) { return std::string(); };
    return probe;
}

WindowRecord Window(int desktop, std::string cls = "Window") {
    WindowRecord w;
    w.desktop = desktop;
    w.cls = std::move(cls);
    return w;
}

WindowRecord Folder(int desktop, const std::string& path) {
    WindowRecord w = Window(desktop, "CabinetWClass");
    w.data["tabs"] = nlohmann::ordered_json::array({path});
    w.data["active"] = 0;
    return w;
}

AppRecord App(std::string exe, std::vector<WindowRecord> windows) {
    AppRecord app;
    app.exe = std::move(exe);
    app.launch.known = true;
    app.windows = std::move(windows);
    return app;
}

std::string NameOf(const AppRecord& app) {
    std::string name = FileNameOf(app.exe);
    return name.substr(0, name.find('.'));
}

}  // namespace

TEST_CASE("the confirm dialog groups apps by what will come back") {
    Snapshot s;
    s.apps.push_back(App("C:\\Windows\\explorer.exe",
                         {Folder(0, "C:\\Work"), Folder(1, "D:\\Gone"), Folder(1, "C:\\Docs")}));
    s.apps.push_back(App("C:\\Apps\\Tree.exe", {Window(0)}));
    s.apps.push_back(App("C:\\Apps\\Tree.exe", {Window(1)}));  // a second instance
    AppRecord taskmgr = App("C:\\Windows\\System32\\Taskmgr.exe", {Window(0)});
    taskmgr.elevated = true;
    s.apps.push_back(taskmgr);
    s.apps.push_back(App("C:\\Apps\\Edit.exe", {Window(0), Window(0)}));

    Config config;
    config.apps.push_back(AppRule{.match = "edit.exe", .launch = CustomLaunch{"C:\\Apps\\Edit.exe", {}, {}}});

    const ExitPreview p = PreviewExit(s, ProbeWithFolders({"C:\\Work", "C:\\Docs"}), config, NameOf);
    CHECK(p.windows == 6);  // 2 folders, 2 Tree windows, 2 Edit windows
    CHECK(p.desktops == 2);
    CHECK(p.reopened == std::vector<PreviewEntry>{{"explorer", 2, ""}, {"Edit", 2, ""}});
    CHECK(p.started == std::vector<PreviewEntry>{{"Tree", 2, ""}});
    REQUIRE(p.notReopened.size() == 2);
    CHECK(p.notReopened[0].name == "explorer");
    CHECK(p.notReopened[0].reason == "its folder is not available (D:\\Gone)");
    CHECK(p.notReopened[1] == PreviewEntry{"Taskmgr", 1, "it runs as administrator"});

    CHECK(PreviewHeadline(p) == "Reopen 6 windows on 2 desktops when you sign back in?");
    CHECK(PreviewBody(p) ==
          "Reopened as they were:  explorer (2), Edit (2)\n"
          "Started again and placed:  Tree (2)\n"
          "Not reopened:\n"
          "    explorer: its folder is not available (D:\\Gone)\n"
          "    Taskmgr: it runs as administrator");
}

TEST_CASE("the headline for one window, one desktop or none") {
    ExitPreview p;
    CHECK(PreviewHeadline(p) == "None of the open windows can be reopened.");
    p.windows = 1;
    p.desktops = 1;
    CHECK(PreviewHeadline(p) == "Reopen 1 window when you sign back in?");
    CHECK(PreviewBody(p).empty());
}

TEST_CASE("the restore notification counts windows and names what did not come back") {
    Snapshot s;
    s.apps.push_back(App("C:\\Apps\\Tree.exe", {Window(0), Window(0)}));
    s.apps.push_back(App("C:\\Apps\\Edit.exe", {Window(0)}));
    s.apps.push_back(App("C:\\Apps\\Mgr.exe", {Window(0)}));

    RestoreReport report;
    const auto outcome = [](size_t app, size_t window, PlaceStatus status) {
        PlaceOutcome o;
        o.app = app;
        o.window = window;
        o.status = status;
        return o;
    };
    report.place.outcomes = {outcome(0, 0, PlaceStatus::Reopened), outcome(0, 1, PlaceStatus::InPlace),
                             outcome(1, 0, PlaceStatus::Moved), outcome(2, 0, PlaceStatus::Elevated)};
    Notice n = SummariseRestore(s, report, NameOf);
    CHECK(n.title == "3 of 4 windows reopened");
    CHECK(n.text == "Not reopened: Mgr.");

    report.place.outcomes[3].status = PlaceStatus::Moved;
    n = SummariseRestore(s, report, NameOf);
    CHECK(n.title == "All 4 windows reopened");
    CHECK(n.text == "Everything is where it was.");

    report.place.outcomes[0].status = PlaceStatus::Failed;
    report.place.outcomes[1].status = PlaceStatus::NotOpen;
    report.place.desktopError = "could not switch desktops";
    n = SummariseRestore(s, report, NameOf);
    CHECK(n.title == "2 of 4 windows reopened");
    CHECK(n.text == "Not reopened: Tree. Virtual desktops: could not switch desktops.");

    report.cancelled = true;
    CHECK(SummariseRestore(s, report, NameOf).title == "Restore cancelled");
    CHECK(SummariseRestore(s, RestoreReport{}, NameOf).title == "Nothing to reopen");
}

TEST_CASE("the tray glyph is drawn with soft edges") {
    const int size = 24;
    const auto at = [size](const std::vector<std::uint32_t>& px, int x, int y) {
        return px[static_cast<size_t>(y * size + x)];
    };
    const std::vector<std::uint32_t> idle = RenderGlyph(size, -1, 0xFFFFFF);
    CHECK(at(idle, 12, 12) == 0);  // the centre is empty
    CHECK(at(idle, 0, 0) == 0);    // so are the corners
    CHECK((at(idle, 12, 20) >> 24) > 200);  // the arc runs through the bottom
    CHECK((at(idle, 12, 20) & 0xFFFFFF) == 0xFFFFFF);
    bool soft = false;
    for (const std::uint32_t p : idle) soft |= (p >> 24) > 0 && (p >> 24) < 255;
    CHECK(soft);

    // Progress: full where it is filled, faint where it is not.
    const std::vector<std::uint32_t> half = RenderGlyph(size, 0.5, 0xFFFFFF);
    const std::uint32_t right = at(half, 20, 12) >> 24;  // a quarter of the way round
    const std::uint32_t left = at(half, 3, 12) >> 24;    // three quarters
    CHECK(right > 200);
    CHECK(left > 20);
    CHECK(left < 120);
    const std::vector<std::uint32_t> none = RenderGlyph(size, 0, 0xFFFFFF);
    CHECK((at(none, 20, 12) >> 24) < 120);
}
