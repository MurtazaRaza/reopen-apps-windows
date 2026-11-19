#include <doctest/doctest.h>

#include "capture/window_filter.h"

using namespace reopener;

namespace {

// An ordinary app window on the current desktop.
WindowFacts Ordinary() {
    WindowFacts f;
    f.title = L"Document - Editor";
    f.cls = L"EditorWindow";
    f.visible = true;
    f.desktopKnown = true;
    f.onCurrentDesktop = true;
    return f;
}

}  // namespace

TEST_CASE("an ordinary visible window is kept") {
    CHECK(ClassifyWindow(Ordinary()) == Reject::None);
}

TEST_CASE("invisible, untitled and own windows are dropped") {
    WindowFacts f = Ordinary();
    f.visible = false;
    CHECK(ClassifyWindow(f) == Reject::NotVisible);

    f = Ordinary();
    f.title.clear();
    CHECK(ClassifyWindow(f) == Reject::NoTitle);

    f = Ordinary();
    f.ownProcess = true;
    CHECK(ClassifyWindow(f) == Reject::OwnProcess);
}

TEST_CASE("shell surfaces are dropped by class") {
    for (const wchar_t* cls : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                               L"Windows.UI.Core.CoreWindow"}) {
        WindowFacts f = Ordinary();
        f.cls = cls;
        CHECK(ClassifyWindow(f) == Reject::ShellSurface);
    }

    // The store-app frame is the real window of a store app and must survive.
    WindowFacts frame = Ordinary();
    frame.cls = L"ApplicationFrameWindow";
    CHECK(ClassifyWindow(frame) == Reject::None);
}

TEST_CASE("tool windows are dropped") {
    WindowFacts f = Ordinary();
    f.toolWindow = true;
    CHECK(ClassifyWindow(f) == Reject::ToolWindow);
}

TEST_CASE("owned windows are dropped unless they ask for a taskbar button") {
    WindowFacts f = Ordinary();
    f.hasOwner = true;
    CHECK(ClassifyWindow(f) == Reject::Owned);

    f.appWindow = true;
    CHECK(ClassifyWindow(f) == Reject::None);
}

TEST_CASE("no-activate windows are dropped unless they ask for a taskbar button") {
    WindowFacts f = Ordinary();
    f.noActivate = true;
    CHECK(ClassifyWindow(f) == Reject::NoActivate);

    f.appWindow = true;
    CHECK(ClassifyWindow(f) == Reject::None);
}

TEST_CASE("zero-size windows are dropped unless minimised") {
    WindowFacts f = Ordinary();
    f.zeroSize = true;
    CHECK(ClassifyWindow(f) == Reject::ZeroSize);

    f.minimized = true;
    CHECK(ClassifyWindow(f) == Reject::None);
}

TEST_CASE("cloaking distinguishes other desktops from placeholders") {
    SUBCASE("cloaked by the shell on another desktop: a real window, kept") {
        WindowFacts f = Ordinary();
        f.cloakedByShell = true;
        f.onCurrentDesktop = false;
        CHECK(ClassifyWindow(f) == Reject::None);
    }
    SUBCASE("cloaked by the shell on the current desktop: a suspended placeholder") {
        WindowFacts f = Ordinary();
        f.cloakedByShell = true;
        CHECK(ClassifyWindow(f) == Reject::CloakedOnCurrentDesktop);
    }
    SUBCASE("cloaked by the shell with no desktop") {
        WindowFacts f = Ordinary();
        f.cloakedByShell = true;
        f.desktopKnown = false;
        f.onCurrentDesktop = false;
        CHECK(ClassifyWindow(f) == Reject::CloakedUnknownDesktop);
    }
    SUBCASE("cloaked by the app itself") {
        WindowFacts f = Ordinary();
        f.cloakedByApp = true;
        f.onCurrentDesktop = false;
        CHECK(ClassifyWindow(f) == Reject::CloakedByApp);
    }
    SUBCASE("uncloaked window with no desktop reported is still kept") {
        WindowFacts f = Ordinary();
        f.desktopKnown = false;
        f.onCurrentDesktop = false;
        CHECK(ClassifyWindow(f) == Reject::None);
    }
}

TEST_CASE("every verdict has a distinct name") {
    CHECK(std::string(RejectName(Reject::None)) == "kept");
    CHECK(std::string(RejectName(Reject::CloakedOnCurrentDesktop)) !=
          std::string(RejectName(Reject::CloakedUnknownDesktop)));
}
