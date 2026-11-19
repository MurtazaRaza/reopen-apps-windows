#include <doctest/doctest.h>

#include "restore/layout.h"

using namespace reopener;

namespace {

MonitorRecord Laptop() {
    return MonitorRecord{"panel", "\\\\.\\DISPLAY1", "", true, Rect{0, 0, 2560, 1600},
                         Rect{0, 0, 2560, 1528}, 144};
}

MonitorRecord External() {
    return MonitorRecord{"dell", "\\\\.\\DISPLAY2", "DELL", false, Rect{2560, 0, 6400, 2160},
                         Rect{2560, 0, 6400, 2112}, 96};
}

WindowRecord Window(Rect normal, int monitor = 0) {
    WindowRecord w;
    w.title = "w";
    w.cls = "c";
    w.normalRect = normal;
    w.monitor = monitor;
    return w;
}

}  // namespace

TEST_CASE("MapMonitors pairs by ID, then bounds, then falls back to the primary") {
    SUBCASE("unchanged setup") {
        const std::vector<MonitorRecord> setup{Laptop(), External()};
        const auto map = MapMonitors(setup, setup);
        REQUIRE(map.size() == 2);
        CHECK(map[0].current == 0);
        CHECK(map[0].sameGeometry);
        CHECK(map[1].current == 1);
        CHECK(map[1].sameGeometry);
    }
    SUBCASE("ID wins even when the monitor moved in the arrangement") {
        MonitorRecord moved = External();
        moved.bounds = Rect{-3840, 0, 0, 2160};
        moved.work = Rect{-3840, 0, 0, 2112};
        const auto map = MapMonitors({Laptop(), External()}, {moved, Laptop()});
        CHECK(map[0].current == 1);
        CHECK(map[0].sameGeometry);
        CHECK(map[1].current == 0);
        CHECK_FALSE(map[1].sameGeometry);
    }
    SUBCASE("bounds are used when IDs are missing") {
        MonitorRecord a = Laptop();
        a.id.clear();
        MonitorRecord b = Laptop();
        b.id = "something-else";
        const auto map = MapMonitors({a}, {External(), b});
        CHECK(map[0].current == 1);
    }
    SUBCASE("a disconnected monitor falls back to the primary") {
        const auto map = MapMonitors({Laptop(), External()}, {Laptop()});
        CHECK(map[1].current == 0);
        CHECK_FALSE(map[1].sameGeometry);
    }
    SUBCASE("a changed work area is not the same geometry") {
        MonitorRecord tallerTaskbar = Laptop();
        tallerTaskbar.work.bottom = 1500;
        const auto map = MapMonitors({Laptop()}, {tallerTaskbar});
        CHECK(map[0].current == 0);
        CHECK_FALSE(map[0].sameGeometry);
    }
    SUBCASE("no monitors at all") {
        const auto map = MapMonitors({Laptop()}, {});
        CHECK(map[0].current == -1);
    }
}

TEST_CASE("workspace and screen coordinates differ by the work-area inset") {
    MonitorRecord topTaskbar = Laptop();
    topTaskbar.work = Rect{0, 72, 2560, 1600};
    const Rect workspace{100, 100, 500, 400};
    const Rect screen = WorkspaceToScreen(workspace, topTaskbar);
    CHECK(screen == Rect{100, 172, 500, 472});
    CHECK(ScreenToWorkspace(screen, topTaskbar) == workspace);

    // Taskbar at the bottom: no inset, no difference.
    CHECK(WorkspaceToScreen(workspace, Laptop()) == workspace);
}

TEST_CASE("ComputeTarget leaves a window alone when the display is unchanged") {
    const std::vector<MonitorRecord> setup{Laptop()};
    const auto map = MapMonitors(setup, setup);

    WindowRecord w = Window(Rect{132, 90, 2070, 1299});
    w.show = ShowState::Maximized;
    const PlacementTarget t = ComputeTarget(w, setup, setup, map);
    CHECK(t.show == ShowState::Maximized);
    CHECK(t.normalRect == w.normalRect);
    CHECK(t.monitor == 0);
    CHECK_FALSE(t.adjusted);

    SUBCASE("including one that hangs partly off the edge") {
        const WindowRecord partlyOff = Window(Rect{-300, 200, 900, 1000});
        const PlacementTarget target = ComputeTarget(partlyOff, setup, setup, map);
        CHECK(target.normalRect == partlyOff.normalRect);
        CHECK_FALSE(target.adjusted);
    }
    SUBCASE("and keeps a snap rectangle as it was") {
        WindowRecord snapped = Window(Rect{200, 200, 1000, 900});
        snapped.snapRect = Rect{-11, 0, 1291, 1539};
        const PlacementTarget target = ComputeTarget(snapped, setup, setup, map);
        REQUIRE(target.snapRect.has_value());
        CHECK(*target.snapRect == *snapped.snapRect);
        CHECK_FALSE(target.adjusted);
    }
}

TEST_CASE("ComputeTarget pulls an unreachable window back on screen") {
    const std::vector<MonitorRecord> setup{Laptop()};
    const auto map = MapMonitors(setup, setup);

    const PlacementTarget t =
        ComputeTarget(Window(Rect{5000, 3000, 5800, 3600}), setup, setup, map);
    CHECK(t.adjusted);
    CHECK(t.normalRect.Width() == 800);
    CHECK(t.normalRect.Height() == 600);
    CHECK(t.normalRect.left < 2560);
    CHECK(t.normalRect.top < 1528);
}

TEST_CASE("ComputeTarget shrinks geometry left over from a larger display") {
    // Seen on the target PC: a 2902 px wide window on a 2560 px display.
    const std::vector<MonitorRecord> setup{Laptop()};
    const auto map = MapMonitors(setup, setup);

    const PlacementTarget t =
        ComputeTarget(Window(Rect{-11, 115, 2891, 1715}), setup, setup, map);
    CHECK(t.adjusted);
    // Too wide and too tall for the work area: it ends up filling it exactly.
    CHECK(t.normalRect == Rect{0, 0, 2560, 1528});

    // Only too wide: the height and vertical position are kept.
    const PlacementTarget wide =
        ComputeTarget(Window(Rect{-11, 200, 2891, 1000}), setup, setup, map);
    CHECK(wide.normalRect == Rect{0, 200, 2560, 1000});
}

TEST_CASE("ComputeTarget rescales onto the primary when a monitor is gone") {
    const std::vector<MonitorRecord> saved{Laptop(), External()};
    const std::vector<MonitorRecord> current{Laptop()};
    const auto map = MapMonitors(saved, current);

    // Right half of the external monitor's work area.
    const WindowRecord w = Window(Rect{4480, 0, 6400, 2112}, 1);
    const PlacementTarget t = ComputeTarget(w, saved, current, map);

    CHECK(t.monitor == 0);
    CHECK(t.adjusted);
    // Still the right half, now of the laptop's work area.
    CHECK(t.normalRect == Rect{1280, 0, 2560, 1528});
}

TEST_CASE("ComputeTarget converts between work-area insets") {
    MonitorRecord topTaskbar = Laptop();
    topTaskbar.work = Rect{0, 72, 2560, 1600};
    const std::vector<MonitorRecord> saved{Laptop()};
    const std::vector<MonitorRecord> current{topTaskbar};
    const auto map = MapMonitors(saved, current);

    // Fills the saved work area exactly; should fill the new one exactly.
    const PlacementTarget t = ComputeTarget(Window(Rect{0, 0, 2560, 1528}), saved, current, map);
    CHECK(WorkspaceToScreen(t.normalRect, topTaskbar) == topTaskbar.work);
}

TEST_CASE("ComputeTarget passes values through when the monitor is unknown") {
    const std::vector<MonitorRecord> setup{Laptop()};
    const auto map = MapMonitors(setup, setup);

    const WindowRecord w = Window(Rect{10, 10, 500, 400}, -1);
    const PlacementTarget t = ComputeTarget(w, setup, setup, map);
    CHECK(t.normalRect == w.normalRect);
    CHECK(t.monitor == -1);
}

TEST_CASE("SamePlacement") {
    const std::vector<MonitorRecord> setup{Laptop()};
    const auto map = MapMonitors(setup, setup);

    SUBCASE("normal window: compares what is on screen") {
        const WindowRecord saved = Window(Rect{100, 100, 900, 700});
        const PlacementTarget t = ComputeTarget(saved, setup, setup, map);
        CHECK(SamePlacement(t, saved, setup, 1));

        WindowRecord moved = saved;
        moved.normalRect = Rect{120, 100, 920, 700};
        CHECK_FALSE(SamePlacement(t, moved, setup, 1));
        CHECK(SamePlacement(t, moved, setup, 20));
    }
    SUBCASE("a different show state never matches") {
        const WindowRecord saved = Window(Rect{100, 100, 900, 700});
        const PlacementTarget t = ComputeTarget(saved, setup, setup, map);
        WindowRecord maximized = saved;
        maximized.show = ShowState::Maximized;
        CHECK_FALSE(SamePlacement(t, maximized, setup, 1));
    }
    SUBCASE("a restored snap reports the snap rectangle as its normal position") {
        WindowRecord saved = Window(Rect{200, 200, 1000, 900});
        saved.snapRect = Rect{-11, 0, 1291, 1539};
        const PlacementTarget t = ComputeTarget(saved, setup, setup, map);

        const WindowRecord afterRestore = Window(Rect{-11, 0, 1291, 1539});
        CHECK(SamePlacement(t, afterRestore, setup, 1));

        // Sitting at the pre-snap rectangle is not the same thing.
        const WindowRecord unsnapped = Window(Rect{200, 200, 1000, 900});
        CHECK_FALSE(SamePlacement(t, unsnapped, setup, 1));
    }
    SUBCASE("a snapped live window differs from an unsnapped target with the same normal rect") {
        const WindowRecord saved = Window(Rect{200, 200, 1000, 900});
        const PlacementTarget t = ComputeTarget(saved, setup, setup, map);
        WindowRecord snapped = saved;
        snapped.snapRect = Rect{-11, 0, 1291, 1539};
        CHECK_FALSE(SamePlacement(t, snapped, setup, 1));
    }
    SUBCASE("minimised: the restore-to-maximised flag matters") {
        WindowRecord saved = Window(Rect{100, 100, 900, 700});
        saved.show = ShowState::Minimized;
        saved.restoreToMaximized = true;
        const PlacementTarget t = ComputeTarget(saved, setup, setup, map);
        CHECK(SamePlacement(t, saved, setup, 1));

        WindowRecord plain = saved;
        plain.restoreToMaximized = false;
        CHECK_FALSE(SamePlacement(t, plain, setup, 1));
    }
    SUBCASE("maximised: the monitor matters") {
        WindowRecord saved = Window(Rect{100, 100, 900, 700});
        saved.show = ShowState::Maximized;
        const PlacementTarget t = ComputeTarget(saved, setup, setup, map);
        CHECK(SamePlacement(t, saved, setup, 1));

        WindowRecord elsewhere = saved;
        elsewhere.monitor = 1;
        CHECK_FALSE(SamePlacement(t, elsewhere, setup, 1));
    }
}
