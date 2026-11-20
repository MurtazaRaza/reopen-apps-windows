#include <doctest/doctest.h>

#include <map>

#include "restore/matcher.h"

using namespace reopener;

namespace {

WindowRecord Win(std::string title, Rect rect = Rect{0, 0, 800, 600}, std::string cls = "Cls") {
    WindowRecord w;
    w.title = std::move(title);
    w.cls = std::move(cls);
    w.normalRect = rect;
    return w;
}

AppRecord App(std::string exe, std::vector<WindowRecord> windows) {
    AppRecord a;
    a.exe = std::move(exe);
    a.windows = std::move(windows);
    return a;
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

}  // namespace

TEST_CASE("AppKey identifies the application") {
    AppRecord a = App("C:\\Program Files\\App\\App.exe", {});
    AppRecord sameDifferentCase = App("c:\\program files\\app\\APP.EXE", {});
    CHECK(AppKey(a) == AppKey(sameDifferentCase));
    CHECK(AppKey(a) != AppKey(App("C:\\Other\\App.exe", {})));

    // Store apps share one host process; the app ID tells them apart.
    AppRecord calc = App("C:\\Windows\\System32\\ApplicationFrameHost.exe", {});
    calc.aumid = "Microsoft.WindowsCalculator_8wekyb3d8bbwe!App";
    AppRecord settings = calc;
    settings.aumid = "windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel";
    CHECK(AppKey(calc) != AppKey(settings));

    // An ordinary app that happens to set an app ID is still keyed by its executable.
    AppRecord chrome = App("C:\\Chrome\\chrome.exe", {});
    chrome.aumid = "Chrome.UserData.Profile2";
    CHECK(AppKey(chrome) == "c:\\chrome\\chrome.exe");

    CHECK(AppKey(AppRecord{}).empty());
}

TEST_CASE("NormalizeClass strips per-launch parts") {
    CHECK(NormalizeClass("HwndWrapper[SourceTree.exe;;ca38b1f0-1111-2222-3333-444455556666]") ==
          NormalizeClass("HwndWrapper[SourceTree.exe;;00000000-aaaa-bbbb-cccc-ddddeeeeffff]"));
    CHECK(NormalizeClass("HwndWrapper[A.exe;;x]") != NormalizeClass("HwndWrapper[B.exe;;x]"));
    CHECK(NormalizeClass("Afx:00400000:b:00010003:00000006:0a1b2c3d") == "Afx");
    CHECK(NormalizeClass("Chrome_WidgetWin_1") == "Chrome_WidgetWin_1");
    CHECK(NormalizeClass("WindowsForms10.Window.8.app.0.141b42a_r6_ad1") ==
          NormalizeClass("WindowsForms10.Window.8.app.0.2bf8098_r8_ad1"));
    CHECK(NormalizeClass("WindowsForms10.Window.8.app.0.141b42a_r6_ad1") !=
          NormalizeClass("WindowsForms10.EDIT.app.0.141b42a_r6_ad1"));
}

TEST_CASE("SameApp accepts the same executable or the same app ID") {
    AppRecord saved = App("C:\\Apps\\Tree\\app-3.4.31\\Tree.exe", {});
    CHECK(SameApp(saved, App("c:\\apps\\tree\\app-3.4.31\\tree.exe", {})));
    CHECK(!SameApp(saved, App("C:\\Apps\\Tree\\app-3.4.32\\Tree.exe", {})));

    // After an update the folder differs, but the app ID does not.
    saved.aumid = "com.squirrel.Tree.Tree";
    AppRecord updated = App("C:\\Apps\\Tree\\app-3.4.32\\Tree.exe", {});
    updated.aumid = "com.squirrel.tree.tree";
    CHECK(SameApp(saved, updated));

    CHECK(!SameApp(AppRecord{}, AppRecord{}));
}

TEST_CASE("adopted processes match a saved app whatever their executable") {
    Snapshot saved;
    saved.apps.push_back(App("C:\\Old\\launcher.exe", {Win("Main")}));
    Snapshot live;
    live.apps.push_back(App("C:\\New\\real.exe", {Win("Main")}));
    live.apps[0].pid = 4242;

    CHECK(MatchWindows(saved, live).empty());

    MatchHints hints;
    hints.adopted[0] = {4242};
    CHECK(MatchWindows(saved, live, hints).size() == 1);

    hints.adopted.clear();
    hints.adopted[0] = {1};  // some other process
    CHECK(MatchWindows(saved, live, hints).empty());
}

TEST_CASE("NormalizeTitle ignores case, padding and unsaved markers") {
    CHECK(NormalizeTitle("  Notes.txt - Editor ") == "notes.txt - editor");
    CHECK(NormalizeTitle("*Notes.txt - Editor") == NormalizeTitle("Notes.txt - Editor"));
    CHECK(NormalizeTitle("\xE2\x97\x8F main.cpp") == NormalizeTitle("main.cpp"));
    CHECK(NormalizeTitle("main.cpp *") == NormalizeTitle("main.cpp"));
    CHECK(NormalizeTitle("*").empty());
}

TEST_CASE("TitleSimilarity counts shared segments") {
    CHECK(TitleSimilarity("a - b - c", "a - b - c") == doctest::Approx(1.0));
    // The project and product segments survive a change of active document.
    CHECK(TitleSimilarity("main.cpp - manic-taxi - Cursor", "menu.cs - manic-taxi - Cursor") ==
          doctest::Approx(2.0 / 3.0));
    CHECK(TitleSimilarity("Inbox - Mail", "Feed | LinkedIn") == doctest::Approx(0.0));
    CHECK(TitleSimilarity("", "anything") == doctest::Approx(0.0));
    // A repeated segment only counts as often as it appears on both sides.
    CHECK(TitleSimilarity("a - a", "a - b") == doctest::Approx(0.5));
}

TEST_CASE("ScoreWindow refuses a different window class") {
    CHECK(ScoreWindow(Win("t", {}, "A"), Win("t", {}, "B"), {}) < 0);
    CHECK(ScoreWindow(Win("t", {}, "A"), Win("t", {}, "A"), {}) > 0);
}

TEST_CASE("ScoreWindow ranks the signals in a sensible order") {
    const Rect here{100, 100, 900, 700};
    const Rect far{5000, 0, 5800, 600};
    const WindowRecord saved = Win("Report - Project - Editor", here);

    const int exact = ScoreWindow(saved, Win("Report - Project - Editor", far), {});
    const int unsavedMarker = ScoreWindow(saved, Win("*Report - Project - Editor", far), {});
    // Another document in the same project: two of three segments agree.
    const int sameProject = ScoreWindow(saved, Win("Budget - Project - Editor", far), {});
    const int sameRectOnly = ScoreWindow(saved, Win("Untitled", here), {});
    // Only the product name agrees, which is true of every window the app has.
    const int productOnly = ScoreWindow(saved, Win("Budget - Other - Editor", far), {});
    const int nothing = ScoreWindow(saved, Win("Untitled", far), {});

    CHECK(exact > unsavedMarker);
    CHECK(unsavedMarker > sameProject);
    CHECK(sameProject > sameRectOnly);
    CHECK(sameRectOnly > productOnly);
    CHECK(productOnly > nothing);
    CHECK(nothing >= 0);

    // The same holds for two-segment titles such as a browser's "Page - Browser".
    const WindowRecord page = Win("News - Browser", here);
    CHECK(ScoreWindow(page, Win("Loading", here), {}) >
          ScoreWindow(page, Win("Mail - Browser", far), {}));

    // The same handle in the same process outweighs everything else.
    WindowRecord a = Win("Old title", Rect{0, 0, 10, 10});
    a.hwnd = 0x1234;
    WindowRecord b = Win("Completely different", Rect{900, 900, 1000, 1000});
    b.hwnd = 0x1234;
    MatchContext same;
    same.sameProcess = true;
    CHECK(ScoreWindow(a, b, same) > exact);
    // ...but only when we know it is the same process.
    CHECK(ScoreWindow(a, b, {}) < exact);
}

TEST_CASE("MatchWindows pairs by title within an app") {
    Snapshot saved;
    saved.apps.push_back(App("c:\\ed.exe", {Win("a.txt - Ed"), Win("b.txt - Ed"), Win("c.txt - Ed")}));
    Snapshot live;
    live.apps.push_back(App("C:\\Ed.exe", {Win("c.txt - Ed"), Win("a.txt - Ed"), Win("b.txt - Ed")}));

    const Pairing p = Pair(saved, live);
    REQUIRE(p.size() == 3);
    CHECK(p.at({0, 0}) == std::pair<size_t, size_t>{0, 1});
    CHECK(p.at({0, 1}) == std::pair<size_t, size_t>{0, 2});
    CHECK(p.at({0, 2}) == std::pair<size_t, size_t>{0, 0});
}

TEST_CASE("MatchWindows never pairs windows of different apps") {
    Snapshot saved;
    saved.apps.push_back(App("c:\\one.exe", {Win("Same title")}));
    Snapshot live;
    live.apps.push_back(App("c:\\two.exe", {Win("Same title")}));
    CHECK(MatchWindows(saved, live).empty());
}

TEST_CASE("MatchWindows falls back to position when titles are no help") {
    // Two browser windows whose tabs have both changed since the save.
    Snapshot saved;
    saved.apps.push_back(App("c:\\br.exe", {Win("News - Browser", Rect{0, 0, 1200, 900}),
                                            Win("Mail - Browser", Rect{1300, 100, 2500, 1400})}));
    Snapshot live;
    live.apps.push_back(App("c:\\br.exe", {Win("Search - Browser", Rect{1300, 100, 2500, 1400}),
                                           Win("Docs - Browser", Rect{0, 0, 1200, 900})}));

    const Pairing p = Pair(saved, live);
    REQUIRE(p.size() == 2);
    CHECK(p.at({0, 0}) == std::pair<size_t, size_t>{0, 1});
    CHECK(p.at({0, 1}) == std::pair<size_t, size_t>{0, 0});
}

TEST_CASE("MatchWindows tells two instances of one app apart by their arguments") {
    auto unity = [](const char* project, const char* title) {
        AppRecord a = App("d:\\unity\\unity.exe", {Win(title, Rect{0, 0, 2000, 1200}, "UnityWnd")});
        a.launch.known = true;
        a.launch.args = {"-projectpath", project};
        return a;
    };
    Snapshot saved;
    saved.apps.push_back(unity("E:\\taxi", "taxi - MainMenu - Unity"));
    saved.apps.push_back(unity("E:\\delivery", "delivery - Core - Unity"));
    Snapshot live;
    // Scenes changed, so titles only partly agree; the instances are also listed the other way.
    live.apps.push_back(unity("E:\\delivery", "delivery - Shop - Unity"));
    live.apps.push_back(unity("E:\\taxi", "taxi - Lobby - Unity"));

    const Pairing p = Pair(saved, live);
    REQUIRE(p.size() == 2);
    CHECK(p.at({0, 0}).first == 1);
    CHECK(p.at({1, 0}).first == 0);
}

TEST_CASE("MatchWindows handles unequal counts") {
    Snapshot saved;
    saved.apps.push_back(App("c:\\ed.exe", {Win("a - Ed"), Win("b - Ed")}));

    SUBCASE("fewer live windows: the better fit wins, the other stays unmatched") {
        Snapshot live;
        live.apps.push_back(App("c:\\ed.exe", {Win("b - Ed")}));
        const Pairing p = Pair(saved, live);
        REQUIRE(p.size() == 1);
        CHECK(p.count({0, 1}) == 1);
    }
    SUBCASE("more live windows: extras are left alone") {
        Snapshot live;
        live.apps.push_back(App("c:\\ed.exe", {Win("x - Ed"), Win("b - Ed"), Win("a - Ed")}));
        const Pairing p = Pair(saved, live);
        REQUIRE(p.size() == 2);
        CHECK(p.at({0, 0}).second == 2);
        CHECK(p.at({0, 1}).second == 1);
    }
    SUBCASE("nothing live") { CHECK(MatchWindows(saved, Snapshot{}).empty()); }
}

TEST_CASE("MatchWindows trusts window handles only within one sign-in and process") {
    WindowRecord savedA = Win("Old A");
    savedA.hwnd = 0x100;
    WindowRecord savedB = Win("Old B");
    savedB.hwnd = 0x200;
    // Titles have swapped: by title alone A would pair with the window now called "Old A".
    WindowRecord liveA = Win("Old B");
    liveA.hwnd = 0x100;
    WindowRecord liveB = Win("Old A");
    liveB.hwnd = 0x200;

    Snapshot saved;
    saved.logonSession.id = "0:1";
    saved.apps.push_back(App("c:\\ed.exe", {savedA, savedB}));
    saved.apps[0].pid = 42;
    Snapshot live;
    live.apps.push_back(App("c:\\ed.exe", {liveA, liveB}));
    live.apps[0].pid = 42;

    SUBCASE("same sign-in, same process: handles decide") {
        live.logonSession.id = "0:1";
        const Pairing p = Pair(saved, live);
        CHECK(p.at({0, 0}).second == 0);
        CHECK(p.at({0, 1}).second == 1);
    }
    SUBCASE("after a new sign-in a matching handle is coincidence: titles decide") {
        live.logonSession.id = "0:2";
        const Pairing p = Pair(saved, live);
        CHECK(p.at({0, 0}).second == 1);
        CHECK(p.at({0, 1}).second == 0);
    }
    SUBCASE("same sign-in but a different process: titles decide") {
        live.logonSession.id = "0:1";
        live.apps[0].pid = 43;
        const Pairing p = Pair(saved, live);
        CHECK(p.at({0, 0}).second == 1);
    }
}

TEST_CASE("MatchWindows matches a WPF window across launches") {
    Snapshot saved;
    saved.apps.push_back(
        App("c:\\st.exe", {Win("Sourcetree", {}, "HwndWrapper[SourceTree.exe;;aaaa]")}));
    Snapshot live;
    live.apps.push_back(
        App("c:\\st.exe", {Win("Sourcetree", {}, "HwndWrapper[SourceTree.exe;;bbbb]")}));
    CHECK(MatchWindows(saved, live).size() == 1);
}
