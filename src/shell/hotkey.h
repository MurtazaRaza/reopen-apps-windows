#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace reopener {

struct Hotkey {
    unsigned modifiers = 0;  // MOD_CONTROL, MOD_ALT, MOD_SHIFT, MOD_WIN
    unsigned key = 0;        // virtual-key code

    bool operator==(const Hotkey&) const = default;
};

// Reads "Ctrl+Alt+R", "Win+Shift+F12", "ctrl + alt + pause". Needs at least one of Ctrl, Alt
// and Win (Shift alone would take a key away from typing). Keys: A-Z, 0-9, F1-F24, and
// Insert, Delete, Home, End, PageUp, PageDown, Pause, Space, Escape, Backspace, Tab, Enter,
// Up, Down, Left, Right. Null, with `error` set, for anything else.
std::optional<Hotkey> ParseHotkey(std::string_view text, std::string* error);

}  // namespace reopener
