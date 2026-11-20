#include "shell/tray_icon.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace reopener {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kSamples = 4;  // per axis, per pixel

struct Vec {
    double x = 0;
    double y = 0;
};

// Degrees clockwise from twelve o'clock, as screen coordinates have y pointing down.
double AngleOf(double dx, double dy) {
    double degrees = std::atan2(dx, -dy) * 180.0 / kPi;
    if (degrees < 0) degrees += 360.0;
    return degrees;
}

Vec OnCircle(Vec c, double r, double degrees) {
    const double a = degrees * kPi / 180.0;
    return Vec{c.x + r * std::sin(a), c.y - r * std::cos(a)};
}

double Cross(Vec a, Vec b, Vec p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); }

bool InTriangle(Vec a, Vec b, Vec c, Vec p) {
    const double d1 = Cross(a, b, p);
    const double d2 = Cross(b, c, p);
    const double d3 = Cross(c, a, p);
    const bool negative = d1 < 0 || d2 < 0 || d3 < 0;
    const bool positive = d1 > 0 || d2 > 0 || d3 > 0;
    return !(negative && positive);
}

struct Ring {
    Vec center;
    double radius = 0;
    double width = 0;

    bool On(Vec p) const {
        const double r = std::hypot(p.x - center.x, p.y - center.y);
        return std::abs(r - radius) <= width / 2;
    }
    bool OnArc(Vec p, double from, double to) const {
        if (!On(p)) return false;
        const double a = AngleOf(p.x - center.x, p.y - center.y);
        return a >= from && a <= to;
    }
};

}  // namespace

std::vector<std::uint32_t> RenderGlyph(int size, double progress, std::uint32_t rgb) {
    std::vector<std::uint32_t> pixels(static_cast<size_t>(size) * static_cast<size_t>(size), 0);
    if (size <= 0) return pixels;

    const double s = static_cast<double>(size);
    Ring ring;
    ring.center = Vec{s / 2, s / 2};
    ring.width = std::max(2.0, s * 0.13);
    ring.radius = s / 2 - ring.width / 2 - s * 0.1;

    // The idle arrow: an arc with a gap at the top, its head pointing clockwise into the gap.
    constexpr double kArcFrom = 45.0;
    constexpr double kArcTo = 300.0;
    const Vec base = OnCircle(ring.center, ring.radius, kArcTo);
    const double t = kArcTo * kPi / 180.0;
    const Vec along{std::cos(t), std::sin(t)};    // clockwise tangent
    const Vec outward{std::sin(t), -std::cos(t)};  // away from the centre
    const double half = ring.width * 1.35;
    const double length = ring.width * 1.7;
    const Vec tip{base.x + along.x * length, base.y + along.y * length};
    const Vec outer{base.x + outward.x * half, base.y + outward.y * half};
    const Vec inner{base.x - outward.x * half, base.y - outward.y * half};

    const bool busy = progress >= 0;
    const double filled = std::clamp(progress, 0.0, 1.0) * 360.0;

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            int strong = 0;
            int faint = 0;
            for (int sy = 0; sy < kSamples; ++sy) {
                for (int sx = 0; sx < kSamples; ++sx) {
                    const Vec p{x + (sx + 0.5) / kSamples, y + (sy + 0.5) / kSamples};
                    if (busy) {
                        if (filled > 0 && ring.OnArc(p, 0.0, filled)) {
                            ++strong;
                        } else if (ring.On(p)) {
                            ++faint;
                        }
                    } else if (ring.OnArc(p, kArcFrom, kArcTo) || InTriangle(tip, outer, inner, p)) {
                        ++strong;
                    }
                }
            }
            constexpr double total = kSamples * kSamples;
            const double a = strong / total + 0.3 * (faint / total);
            const auto alpha = static_cast<std::uint32_t>(std::lround(std::min(a, 1.0) * 255.0));
            if (alpha > 0) {
                pixels[static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)] =
                    (alpha << 24) | (rgb & 0x00FFFFFF);
            }
        }
    }
    return pixels;
}

HICON MakeGlyphIcon(int size, double progress, bool lightBackground) {
    const std::uint32_t rgb = lightBackground ? 0x1F1F1F : 0xFFFFFF;
    const std::vector<std::uint32_t> pixels = RenderGlyph(size, progress, rgb);

    BITMAPV5HEADER header = {};
    header.bV5Size = sizeof(header);
    header.bV5Width = size;
    header.bV5Height = -size;  // top row first
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00FF0000;
    header.bV5GreenMask = 0x0000FF00;
    header.bV5BlueMask = 0x000000FF;
    header.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS,
                                     &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!color || !bits) return nullptr;
    std::memcpy(bits, pixels.data(), pixels.size() * sizeof(std::uint32_t));

    const size_t stride = static_cast<size_t>((size + 15) / 16 * 2);
    const std::vector<std::uint8_t> zeros(stride * static_cast<size_t>(size), 0);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, zeros.data());

    ICONINFO info = {};
    info.fIcon = TRUE;
    info.hbmMask = mask;
    info.hbmColor = color;
    HICON icon = CreateIconIndirect(&info);
    DeleteObject(color);
    if (mask) DeleteObject(mask);
    return icon;
}

bool TaskbarIsLight() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) {
        return false;
    }
    return value != 0;
}

}  // namespace reopener
