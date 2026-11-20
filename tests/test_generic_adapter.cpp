#include <doctest/doctest.h>

#include <set>

#include "adapters/generic_adapter.h"

using namespace reopener;

namespace {

Probe ProbeWith(std::set<std::string> files) {
    Probe probe;
    probe.fileExists = [files = std::move(files)](const std::string& path) {
        return files.contains(path);
    };
    return probe;
}

AppRecord App(std::string exe, std::vector<std::string> args = {}, std::string cwd = {}) {
    AppRecord app;
    app.exe = std::move(exe);
    app.launch.known = true;
    app.launch.args = std::move(args);
    app.launch.cwd = std::move(cwd);
    return app;
}

// Asks for an app none of whose windows is open.
LaunchPlan Plan(const AppRecord& app, const Probe& probe) {
    LaunchRequest request;
    request.missing = {0};
    return GenericAdapter().PlanLaunch(app, request, probe);
}

}  // namespace

TEST_CASE("generic adapter replays the program, arguments and folder") {
    const AppRecord app = App("C:\\Tools\\Edit.exe", {"--new-window", "C:\\My Docs\\a.txt"},
                              "C:\\My Docs");
    const LaunchPlan plan = Plan(app, ProbeWith({}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.refusal.empty());
    CHECK(plan.steps[0].kind == LaunchStep::Kind::Process);
    CHECK(plan.steps[0].exe == "C:\\Tools\\Edit.exe");
    CHECK(plan.steps[0].args == app.launch.args);
    CHECK(plan.steps[0].cwd == "C:\\My Docs");
}

TEST_CASE("generic adapter starts an app whose arguments could not be read with none") {
    AppRecord app = App("C:\\Tools\\Edit.exe");
    app.launch.known = false;
    const LaunchPlan plan = Plan(app, ProbeWith({}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].args.empty());
}

TEST_CASE("generic adapter refuses what it must not start") {
    AppRecord elevated = App("C:\\Windows\\System32\\Taskmgr.exe", {"/4"});
    elevated.elevated = true;
    CHECK(Plan(elevated, ProbeWith({})).steps.empty());
    CHECK(!Plan(elevated, ProbeWith({})).refusal.empty());

    const LaunchPlan unknown = Plan(App(""), ProbeWith({}));
    CHECK(unknown.steps.empty());
    CHECK(!unknown.refusal.empty());
}

TEST_CASE("generic adapter does not start an app that has a window open") {
    LaunchRequest request;
    request.missing = {1};
    request.open = {0};
    const LaunchPlan plan =
        GenericAdapter().PlanLaunch(App("C:\\Tools\\Edit.exe"), request, ProbeWith({}));
    CHECK(plan.steps.empty());
    CHECK(plan.refusal.empty());  // not a refusal: the app is simply running
}

TEST_CASE("packaged apps are started by app ID") {
    AppRecord claude = App("C:\\Program Files\\WindowsApps\\Claude_1.0_x64__abc\\app\\claude.exe",
                           {"--flag"});
    claude.aumid = "Claude_abc!Claude";
    CHECK(IsPackagedApp(claude));
    LaunchPlan plan = Plan(claude, ProbeWith({}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].kind == LaunchStep::Kind::PackagedApp);
    CHECK(plan.steps[0].aumid == "Claude_abc!Claude");
    CHECK(plan.steps[0].args == std::vector<std::string>{"--flag"});

    // The frame host's own arguments say nothing about the app inside it.
    AppRecord calc = App("C:\\Windows\\System32\\ApplicationFrameHost.exe", {"-Embedding"});
    calc.aumid = "Microsoft.WindowsCalculator_8wekyb3d8bbwe!App";
    CHECK(IsPackagedApp(calc));
    plan = Plan(calc, ProbeWith({}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].kind == LaunchStep::Kind::PackagedApp);
    CHECK(plan.steps[0].args.empty());

    // An ordinary program that sets an app ID on its windows is still started by path.
    AppRecord chrome = App("C:\\Chrome\\chrome.exe");
    chrome.aumid = "Chrome.UserData.Profile1";
    CHECK(!IsPackagedApp(chrome));
    AppRecord squirrel = App("C:\\Users\\u\\AppData\\Local\\SourceTree\\app-3.4.31\\SourceTree.exe");
    squirrel.aumid = "com.squirrel.SourceTree.SourceTree";
    CHECK(!IsPackagedApp(squirrel));
}

TEST_CASE("Docker Desktop is started through its entry point") {
    const std::string frontend = "C:\\Docker\\frontend\\Docker Desktop.exe";
    const std::string entry = "C:\\Docker\\Docker Desktop.exe";
    const AppRecord app = App(frontend, {"--reason=open-tray", "--name=dashboard"}, "C:\\Other");

    LaunchPlan plan = Plan(app, ProbeWith({entry}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].exe == entry);
    CHECK(plan.steps[0].args.empty());
    CHECK(plan.steps[0].cwd.empty());

    // Without the entry point there is nothing better than what was saved.
    plan = Plan(app, ProbeWith({}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].exe == frontend);
}

TEST_CASE("Squirrel apps are started through the launcher beside the version folders") {
    const std::string versioned = "C:\\Apps\\Tree\\app-3.4.31\\Tree.exe";
    const std::string stub = "C:\\Apps\\Tree\\Tree.exe";
    const AppRecord app = App(versioned, {"--open", "repo"}, "C:\\Apps\\Tree\\app-3.4.31");

    LaunchPlan plan = Plan(app, ProbeWith({stub}));
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].exe == stub);
    CHECK(plan.steps[0].args == app.launch.args);
    CHECK(plan.steps[0].cwd.empty());  // the old version's folder must not be reused

    // A working folder elsewhere is kept.
    plan = Plan(App(versioned, {}, "D:\\Work"), ProbeWith({stub}));
    CHECK(plan.steps[0].cwd == "D:\\Work");

    // No launcher: start what was saved.
    plan = Plan(app, ProbeWith({}));
    CHECK(plan.steps[0].exe == versioned);

    // "app-" has to be followed by a version.
    plan = Plan(App("C:\\Apps\\app-store\\Tree.exe"),
                                       ProbeWith({"C:\\Apps\\Tree.exe"}));
    CHECK(plan.steps[0].exe == "C:\\Apps\\app-store\\Tree.exe");
}

TEST_CASE("every app has an adapter, the dedicated ones first") {
    CHECK(std::string(AdapterFor(App("C:\\Anything.exe")).Name()) == "generic");
    CHECK(std::string(AdapterFor(AppRecord{}).Name()) == "generic");
    CHECK(std::string(AdapterFor(App("C:\\Windows\\explorer.exe")).Name()) == "explorer");
    CHECK(std::string(AdapterFor(App("D:\\Unity\\6000.1\\Editor\\Unity.exe")).Name()) == "unity");
    CHECK(std::string(AdapterFor(App("C:\\Program Files\\cursor\\Cursor.exe")).Name()) == "cursor");
    CHECK(std::string(AdapterFor(App("C:\\Chrome\\Application\\chrome.exe")).Name()) == "chrome");
    // The Hub is an ordinary app.
    CHECK(std::string(AdapterFor(App("C:\\Unity Hub\\Unity Hub.exe")).Name()) == "generic");
}

TEST_CASE("path helpers") {
    CHECK(FileNameOf("C:\\a\\b.exe") == "b.exe");
    CHECK(FileNameOf("b.exe") == "b.exe");
    CHECK(FolderOf("C:\\a\\b.exe") == "C:\\a");
    CHECK(FolderOf("b.exe").empty());
    CHECK(NormalizePath("E:/Projs/Thing/") == "e:\\projs\\thing");
    CHECK(NormalizePath("C:\\") == "c:\\");

    const std::vector<std::string> args = {"-useHub", "-projectpath", "E:\\P", "--dir=C:\\D"};
    CHECK(ArgValue(args, "-projectPath") == "E:\\P");
    CHECK(ArgValue(args, "--dir") == "C:\\D");
    CHECK(ArgValue(args, "--missing").empty());
    CHECK(ArgValue({"-projectPath"}, "-projectPath").empty());
}
