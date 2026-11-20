#pragma once

#include <windows.h>

#include <cstdint>
#include <vector>

namespace reopener {

// The tray glyph as size x size pixels, top row first, each 0xAARRGGBB with straight alpha.
// progress < 0: the idle glyph, a circular arrow. 0 to 1: a ring filled that far clockwise
// from the top, over a faint full ring.
std::vector<std::uint32_t> RenderGlyph(int size, double progress, std::uint32_t rgb);

// The glyph as an icon, in a colour that shows on the taskbar. The caller destroys it.
HICON MakeGlyphIcon(int size, double progress, bool lightBackground);

// Whether the taskbar uses the light theme.
bool TaskbarIsLight();

}  // namespace reopener
