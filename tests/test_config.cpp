#include <doctest/doctest.h>

#include <windows.h>

#include "core/cmdline.h"
#include "core/config.h"
#include "restore/launch_plan.h"
#include "shell/hotkey.h"

using namespace reopener;

namespace {

Probe AnyProbe() {
    Probe probe;
    probe.fileExists = [](const std::string&) { return true; };
    probe.folderExists = [](const std::string&) { return true; };
    probe.readFile = [](const std::string&) { return std::string(); };
    return probe;
}

AppRecord App(std::string exe, std::string aumid = {}) {
    AppRecord app;
    app.exe = std::move(exe);
    app.aumid = std::move(aumid);
    app.launch.known = true;
    app.windows.push_back(WindowRecord{});
    return app;
}

bool Mentions(const std::vector<std::string>& problems, std::string_view text) {
    for (const std::string& p : problems) {
        if (p.find(text) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("an empty or missing config gives the defaults") {
    std::vector<std::string> problems;
    const Config config = ParseConfig("{}", &problems);
    CHECK(problems.empty());
    CHECK(config == Config{});
    CHECK(config.hotkey.empty());
    CHECK(config.hotkeyAction == "restart");
}

TEST_CASE("config.json is read, comments and all") {
    std::vector<std::string> problems;
    const Config config = ParseConfig(R"({
        // the hotkey
        "hotkey": "Ctrl+Alt+R",
        "hotkeyAction": "Shutdown",
        "denyArgs": ["--Cookie", "/ticket", "x"],
        "apps": [
            { "match": "Docker Desktop.exe", "exclude": true },
            { "match": "SourceTree.exe", "timeoutSeconds": 60, "settleSeconds": 2.5 },
            { "match": "C:\\Tools\\My App.exe",
              "launch": { "exe": "C:\\Tools\\My App.exe", "args": ["--restore"], "cwd": "D:\\Work" } }
        ]
    })", &problems);
    CHECK(problems.empty());
    CHECK(config.hotkey == "Ctrl+Alt+R");
    CHECK(config.hotkeyAction == "shutdown");
    CHECK(config.denyArgs == std::vector<std::string>{"cookie", "ticket", "x"});
    REQUIRE(config.apps.size() == 3);
    CHECK(config.apps[0].exclude);
    CHECK(config.apps[1].appearTimeoutMs == 60000);
    CHECK(config.apps[1].settleMs == 2500);
    REQUIRE(config.apps[2].launch);
    CHECK(config.apps[2].launch->exe == "C:\\Tools\\My App.exe");
    CHECK(config.apps[2].launch->args == std::vector<std::string>{"--restore"});
    CHECK(config.apps[2].launch->cwd == "D:\\Work");
}

TEST_CASE("what is wrong in config.json is said, and the rest is still used") {
    std::vector<std::string> problems;
    const Config config = ParseConfig(R"({
        "hotkey": 5,
        "hotkeyAction": "reboot",
        "colour": "blue",
        "apps": [
            { "exclude": true },
            { "match": "a.exe", "timeoutSeconds": 0 },
            { "match": "b.exe", "launch": { "args": [] } },
            { "match": "c.exe", "exclude": "yes", "extra": 1 },
            "d.exe"
        ]
    })", &problems);
    CHECK(Mentions(problems, "\"hotkey\" must be text"));
    CHECK(Mentions(problems, "\"hotkeyAction\""));
    CHECK(Mentions(problems, "\"colour\" is not a setting"));
    CHECK(Mentions(problems, "apps[0]: needs \"match\""));
    CHECK(Mentions(problems, "apps[1]: \"timeoutSeconds\" must be from 1 to 3600"));
    CHECK(Mentions(problems, "apps[2]: launch: needs \"exe\""));
    CHECK(Mentions(problems, "apps[3]: \"exclude\" must be true or false"));
    CHECK(Mentions(problems, "apps[3]: \"extra\" is not a setting"));
    CHECK(Mentions(problems, "apps[4]: must be an object"));
    CHECK(config.hotkeyAction == "restart");
    REQUIRE(config.apps.size() == 3);  // a.exe, b.exe and c.exe, each without the bad part
    CHECK(!config.apps[0].appearTimeoutMs);
    CHECK(!config.apps[1].launch);
    CHECK(!config.apps[2].exclude);

    problems.clear();
    CHECK(ParseConfig("{ not json", &problems) == Config{});
    CHECK(Mentions(problems, "not valid JSON"));
    problems.clear();
    CHECK(ParseConfig("[1, 2]", &problems) == Config{});
    CHECK(Mentions(problems, "must hold a JSON object"));
}

TEST_CASE("a rule names an app by file name, full path or app ID") {
    AppRule rule;
    rule.match = "code.EXE";
    CHECK(RuleMatches(rule, App("C:\\Users\\me\\AppData\\Local\\Programs\\Code\\Code.exe")));
    CHECK(!RuleMatches(rule, App("C:\\Tools\\Encode.exe")));

    rule.match = "c:/tools/encode.exe";
    CHECK(RuleMatches(rule, App("C:\\Tools\\Encode.exe")));
    CHECK(!RuleMatches(rule, App("D:\\Tools\\Encode.exe")));

    rule.match = "Microsoft.WindowsCalculator_8wekyb3d8bbwe!App";
    CHECK(RuleMatches(rule, App("C:\\Windows\\System32\\ApplicationFrameHost.exe",
                                "microsoft.windowscalculator_8wekyb3d8bbwe!app")));

    Config config;
    config.apps = {AppRule{.match = "a.exe", .exclude = true}, AppRule{.match = "A.exe"}};
    const AppRule* found = FindRule(config, App("C:\\x\\a.exe"));
    REQUIRE(found);
    CHECK(found->exclude);  // the first rule that matches wins
    CHECK(FindRule(config, App("C:\\x\\b.exe")) == nullptr);
}

TEST_CASE("switches named in denyArgs are dropped as secrets are") {
    const std::vector<std::string> args = {"--cookie", "abc", "--name=me", "/TicketId=7", "file.txt"};
    const SanitizedArgs plain = SanitizeArgs(args);
    CHECK(plain.dropped == 0);
    const SanitizedArgs denied = SanitizeArgs(args, {"cookie", "ticket"});
    CHECK(denied.kept == std::vector<std::string>{"--name=me", "file.txt"});
    CHECK(denied.dropped == 3);
}

TEST_CASE("a launch command from config.json replaces the adapter's plan") {
    Config config;
    config.apps.push_back(AppRule{.match = "edit.exe",
                                  .launch = CustomLaunch{"C:\\Tools\\Edit.exe", {"--last"}, "D:\\"}});
    AppRecord app = App("C:\\Apps\\Edit.exe");
    app.launch.args = {"--old"};
    app.windows.push_back(WindowRecord{});

    LaunchRequest request;
    request.missing = {0, 1};
    LaunchPlan plan = PlanFor(app, request, AnyProbe(), config);
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].exe == "C:\\Tools\\Edit.exe");
    CHECK(plan.steps[0].args == std::vector<std::string>{"--last"});
    CHECK(plan.steps[0].cwd == "D:\\");
    CHECK(plan.steps[0].windows.empty());  // it brings back every missing window

    request = LaunchRequest{{1}, {0}};
    CHECK(PlanFor(app, request, AnyProbe(), config).steps.empty());  // running already

    app.elevated = true;
    plan = PlanFor(app, LaunchRequest{{0, 1}, {}}, AnyProbe(), config);
    CHECK(plan.steps.empty());
    CHECK(plan.refusal == "it runs as administrator");

    // Without a rule, the adapter decides: the generic one replays the saved arguments.
    app.elevated = false;
    plan = PlanFor(app, LaunchRequest{{0, 1}, {}}, AnyProbe(), Config{});
    REQUIRE(plan.steps.size() == 1);
    CHECK(plan.steps[0].args == std::vector<std::string>{"--old"});
}

TEST_CASE("timeouts from config.json override the adapter's") {
    Config config;
    config.apps.push_back(AppRule{.match = "slow.exe", .appearTimeoutMs = 90000, .settleMs = 4000});
    const Timeouts slow = TimeoutsFor(App("C:\\x\\slow.exe"), config);
    CHECK(slow.appearMs == 90000);
    CHECK(slow.settleMs == 4000);
    CHECK(slow.quietMs == Timeouts{}.quietMs);
    const Timeouts other = TimeoutsFor(App("C:\\x\\fast.exe"), config);
    CHECK(other.appearMs == Timeouts{}.appearMs);
}

TEST_CASE("hotkeys are read from text") {
    std::string error;
    std::optional<Hotkey> key = ParseHotkey("Ctrl+Alt+R", &error);
    REQUIRE(key);
    CHECK(key->modifiers == (MOD_CONTROL | MOD_ALT));
    CHECK(key->key == 'R');

    key = ParseHotkey(" win + shift + f12 ", &error);
    REQUIRE(key);
    CHECK(key->modifiers == (MOD_WIN | MOD_SHIFT));
    CHECK(key->key == VK_F12);

    key = ParseHotkey("Control+Alt+PageDown", &error);
    REQUIRE(key);
    CHECK(key->key == VK_NEXT);
    CHECK(ParseHotkey("Ctrl+7", &error)->key == '7');
    CHECK(ParseHotkey("Alt+Pause", &error)->key == VK_PAUSE);

    CHECK(!ParseHotkey("Shift+R", &error));
    CHECK(error.find("needs Ctrl, Alt or Win") != std::string::npos);
    CHECK(!ParseHotkey("Ctrl+Alt", &error));
    CHECK(!ParseHotkey("Ctrl+Hyper+R", &error));
    CHECK(error.find("Hyper") != std::string::npos);
    CHECK(!ParseHotkey("Ctrl+F25", &error));
    CHECK(!ParseHotkey("Ctrl++", &error));
    CHECK(!ParseHotkey("", &error));
}
