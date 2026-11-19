#pragma once

namespace reopener {

// Edges in physical pixels. Serialised as [left, top, right, bottom].
struct Rect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    int Width() const { return right - left; }
    int Height() const { return bottom - top; }
    bool Empty() const { return right <= left || bottom <= top; }

    bool operator==(const Rect&) const = default;
};

Rect Offset(const Rect& r, int dx, int dy);

// Sum of the absolute differences of the four edges. 0 means identical.
int EdgeDistance(const Rect& a, const Rect& b);

// True when every edge of a is within tolerance pixels of the same edge of b.
bool NearlyEqual(const Rect& a, const Rect& b, int tolerance);

// True when r is wider or taller than area by more than slack on each side.
bool Oversized(const Rect& r, const Rect& area, int slack);

// Shrinks r, keeping its top-left corner, until it is no larger than area grown by slack on
// each side.
Rect ShrinkToFit(const Rect& r, const Rect& area, int slack);

// Moves r without resizing so that it lies inside area grown by slack on each side. If r is
// larger than that, its top-left is aligned with the grown area's.
Rect MoveInside(const Rect& r, const Rect& area, int slack);

// Moves r the least distance needed so that at least minVisible pixels of it overlap area on
// each axis. Leaves r alone when it already does.
Rect EnsureVisible(const Rect& r, const Rect& area, int minVisible);

// Maps r from one area to another, preserving its position and size relative to the area.
Rect ScaleBetween(const Rect& r, const Rect& from, const Rect& to);

}  // namespace reopener
