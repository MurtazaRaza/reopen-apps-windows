#include <doctest/doctest.h>

#include "core/geometry.h"

using namespace reopener;

namespace {
const Rect kScreen{0, 0, 2560, 1600};
}

TEST_CASE("EdgeDistance and NearlyEqual") {
    const Rect a{10, 20, 110, 220};
    CHECK(EdgeDistance(a, a) == 0);
    CHECK(EdgeDistance(a, Rect{12, 20, 110, 217}) == 5);
    CHECK(NearlyEqual(a, Rect{12, 18, 111, 220}, 2));
    CHECK_FALSE(NearlyEqual(a, Rect{13, 20, 110, 220}, 2));
}

TEST_CASE("Oversized allows for the invisible border") {
    // A maximised window at 150% scaling overhangs each edge by 11 px.
    CHECK_FALSE(Oversized(Rect{-11, -11, 2571, 1611}, kScreen, 16));
    CHECK(Oversized(Rect{-11, 115, 2891, 1715}, kScreen, 16));  // too wide
    CHECK(Oversized(Rect{0, 0, 800, 1700}, kScreen, 16));       // too tall
}

TEST_CASE("ShrinkToFit keeps the top-left corner") {
    const Rect r = ShrinkToFit(Rect{-11, 115, 2891, 1715}, kScreen, 16);
    CHECK(r.left == -11);
    CHECK(r.top == 115);
    CHECK(r.Width() == 2560 + 32);
    CHECK(r.Height() == 1600);

    const Rect small{100, 100, 500, 400};
    CHECK(ShrinkToFit(small, kScreen, 16) == small);
}

TEST_CASE("MoveInside shifts without resizing") {
    SUBCASE("already inside") {
        const Rect r{100, 100, 500, 400};
        CHECK(MoveInside(r, kScreen, 0) == r);
    }
    SUBCASE("off the right and bottom") {
        const Rect r = MoveInside(Rect{2400, 1500, 2800, 1800}, kScreen, 0);
        CHECK(r == Rect{2160, 1300, 2560, 1600});
    }
    SUBCASE("off the left and top") {
        const Rect r = MoveInside(Rect{-300, -50, 100, 250}, kScreen, 0);
        CHECK(r == Rect{0, 0, 400, 300});
    }
    SUBCASE("slack lets the border overhang") {
        const Rect r{-11, -11, 1280, 800};
        CHECK(MoveInside(r, kScreen, 16) == r);
    }
    SUBCASE("larger than the area aligns to its start") {
        const Rect r = MoveInside(Rect{500, 500, 3500, 2500}, kScreen, 0);
        CHECK(r.left == 0);
        CHECK(r.top == 0);
        CHECK(r.Width() == 3000);
    }
}

TEST_CASE("EnsureVisible moves only when too little is on screen") {
    SUBCASE("partly off screen but reachable is left alone") {
        const Rect r{-200, 100, 600, 700};
        CHECK(EnsureVisible(r, kScreen, 100) == r);
    }
    SUBCASE("entirely off the left") {
        const Rect r = EnsureVisible(Rect{-900, 100, -100, 700}, kScreen, 100);
        CHECK(r.right == 100);
        CHECK(r.Width() == 800);
        CHECK(r.top == 100);
    }
    SUBCASE("entirely off the right") {
        const Rect r = EnsureVisible(Rect{3000, 100, 3800, 700}, kScreen, 100);
        CHECK(r.left == 2460);
        CHECK(r.Width() == 800);
    }
    SUBCASE("entirely below") {
        const Rect r = EnsureVisible(Rect{100, 5000, 900, 5600}, kScreen, 100);
        CHECK(r.top == 1500);
        CHECK(r.left == 100);
    }
    SUBCASE("a window narrower than the minimum only needs to be fully on") {
        const Rect r = EnsureVisible(Rect{-500, 100, -450, 700}, kScreen, 100);
        CHECK(r.left == 0);
        CHECK(r.Width() == 50);
    }
}

TEST_CASE("ScaleBetween preserves relative position and size") {
    const Rect from{0, 0, 2000, 1000};
    const Rect to{3000, 100, 4000, 600};  // half the size, elsewhere

    CHECK(ScaleBetween(Rect{0, 0, 2000, 1000}, from, to) == to);
    CHECK(ScaleBetween(Rect{0, 0, 1000, 1000}, from, to) == Rect{3000, 100, 3500, 600});
    CHECK(ScaleBetween(Rect{500, 250, 1500, 750}, from, to) == Rect{3250, 225, 3750, 475});

    // Degenerate areas leave the rectangle untouched instead of dividing by zero.
    const Rect r{1, 2, 3, 4};
    CHECK(ScaleBetween(r, Rect{}, to) == r);
}
