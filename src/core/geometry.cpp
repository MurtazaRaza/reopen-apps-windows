#include "core/geometry.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace reopener {

namespace {

// Shifts the span [lo, hi) the least distance so it overlaps [areaLo, areaHi) by at least need.
int ShiftForOverlap(int lo, int hi, int areaLo, int areaHi, int need) {
    need = std::min({need, hi - lo, areaHi - areaLo});
    if (need <= 0) return 0;
    const int overlap = std::min(hi, areaHi) - std::max(lo, areaLo);
    if (overlap >= need) return 0;
    // Entirely or mostly before the area: pull forward. Otherwise push back.
    if (lo < areaLo) return (areaLo + need) - hi;
    return (areaHi - need) - lo;
}

// Shifts the span so it lies within [areaLo, areaHi); aligns starts when it is too long.
int ShiftInside(int lo, int hi, int areaLo, int areaHi) {
    if (hi - lo >= areaHi - areaLo) return areaLo - lo;
    if (lo < areaLo) return areaLo - lo;
    if (hi > areaHi) return areaHi - hi;
    return 0;
}

int ScaleLength(int value, int from, int to) {
    return static_cast<int>(std::lround(static_cast<double>(value) * to / from));
}

}  // namespace

Rect Offset(const Rect& r, int dx, int dy) {
    return Rect{r.left + dx, r.top + dy, r.right + dx, r.bottom + dy};
}

int EdgeDistance(const Rect& a, const Rect& b) {
    return std::abs(a.left - b.left) + std::abs(a.top - b.top) + std::abs(a.right - b.right) +
           std::abs(a.bottom - b.bottom);
}

bool NearlyEqual(const Rect& a, const Rect& b, int tolerance) {
    return std::abs(a.left - b.left) <= tolerance && std::abs(a.top - b.top) <= tolerance &&
           std::abs(a.right - b.right) <= tolerance && std::abs(a.bottom - b.bottom) <= tolerance;
}

bool Oversized(const Rect& r, const Rect& area, int slack) {
    return r.Width() > area.Width() + 2 * slack || r.Height() > area.Height() + 2 * slack;
}

Rect ShrinkToFit(const Rect& r, const Rect& area, int slack) {
    Rect out = r;
    out.right = out.left + std::min(r.Width(), area.Width() + 2 * slack);
    out.bottom = out.top + std::min(r.Height(), area.Height() + 2 * slack);
    return out;
}

Rect MoveInside(const Rect& r, const Rect& area, int slack) {
    const int dx = ShiftInside(r.left, r.right, area.left - slack, area.right + slack);
    const int dy = ShiftInside(r.top, r.bottom, area.top - slack, area.bottom + slack);
    return Offset(r, dx, dy);
}

Rect EnsureVisible(const Rect& r, const Rect& area, int minVisible) {
    const int dx = ShiftForOverlap(r.left, r.right, area.left, area.right, minVisible);
    const int dy = ShiftForOverlap(r.top, r.bottom, area.top, area.bottom, minVisible);
    return Offset(r, dx, dy);
}

Rect ScaleBetween(const Rect& r, const Rect& from, const Rect& to) {
    if (from.Empty() || to.Empty()) return r;
    Rect out;
    out.left = to.left + ScaleLength(r.left - from.left, from.Width(), to.Width());
    out.top = to.top + ScaleLength(r.top - from.top, from.Height(), to.Height());
    out.right = out.left + std::max(1, ScaleLength(r.Width(), from.Width(), to.Width()));
    out.bottom = out.top + std::max(1, ScaleLength(r.Height(), from.Height(), to.Height()));
    return out;
}

}  // namespace reopener
