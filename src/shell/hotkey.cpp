#include "shell/hotkey.h"

#include <windows.h>

#include <map>
#include <vector>

#include "core/strutil.h"

namespace reopener {

namespace {

std::string Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return std::string(s);
}

std::optional<unsigned> KeyCode(const std::string& lower) {
    if (lower.size() == 1) {
        const char c = lower[0];
        if (c >= 'a' && c <= 'z') return static_cast<unsigned>('A' + (c - 'a'));
        if (c >= '0' && c <= '9') return static_cast<unsigned>(c);
        return std::nullopt;
    }
    if (lower.size() >= 2 && lower[0] == 'f') {
        const std::string digits = lower.substr(1);
        if (digits.find_first_not_of("0123456789") == std::string::npos && digits.size() <= 2) {
            const int n = std::stoi(digits);
            if (n >= 1 && n <= 24) return static_cast<unsigned>(VK_F1 + n - 1);
        }
        return std::nullopt;
    }
    static const std::map<std::string, unsigned> named = {
        {"insert", VK_INSERT}, {"ins", VK_INSERT},       {"delete", VK_DELETE},
        {"del", VK_DELETE},    {"home", VK_HOME},        {"end", VK_END},
        {"pageup", VK_PRIOR},  {"pgup", VK_PRIOR},       {"pagedown", VK_NEXT},
        {"pgdn", VK_NEXT},     {"pause", VK_PAUSE},      {"space", VK_SPACE},
        {"escape", VK_ESCAPE}, {"esc", VK_ESCAPE},       {"backspace", VK_BACK},
        {"tab", VK_TAB},       {"enter", VK_RETURN},     {"up", VK_UP},
        {"down", VK_DOWN},     {"left", VK_LEFT},        {"right", VK_RIGHT},
    };
    if (const auto it = named.find(lower); it != named.end()) return it->second;
    return std::nullopt;
}

}  // namespace

std::optional<Hotkey> ParseHotkey(std::string_view text, std::string* error) {
    std::string ignored;
    if (!error) error = &ignored;

    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        const size_t plus = text.find('+', start);
        parts.push_back(Trim(text.substr(start, plus == std::string_view::npos ? text.npos : plus - start)));
        if (plus == std::string_view::npos) break;
        start = plus + 1;
    }

    Hotkey hotkey;
    bool haveKey = false;
    for (size_t i = 0; i < parts.size(); ++i) {
        const std::string lower = ToLowerAscii(parts[i]);
        if (lower.empty()) {
            *error = "the hotkey \"" + std::string(text) + "\" has an empty part";
            return std::nullopt;
        }
        unsigned modifier = 0;
        if (lower == "ctrl" || lower == "control") modifier = MOD_CONTROL;
        if (lower == "alt") modifier = MOD_ALT;
        if (lower == "shift") modifier = MOD_SHIFT;
        if (lower == "win" || lower == "windows") modifier = MOD_WIN;
        const bool last = i + 1 == parts.size();
        if (modifier != 0 && !last) {
            hotkey.modifiers |= modifier;
            continue;
        }
        if (!last) {
            *error = "in the hotkey \"" + std::string(text) + "\", \"" + parts[i] +
                     "\" is not Ctrl, Alt, Shift or Win";
            return std::nullopt;
        }
        const std::optional<unsigned> key = KeyCode(lower);
        if (!key) {
            *error = "the hotkey \"" + std::string(text) + "\" ends in \"" + parts[i] +
                     "\", which is not a key it can use";
            return std::nullopt;
        }
        hotkey.key = *key;
        haveKey = true;
    }
    if (!haveKey) {
        *error = "the hotkey \"" + std::string(text) + "\" has no key";
        return std::nullopt;
    }
    if ((hotkey.modifiers & (MOD_CONTROL | MOD_ALT | MOD_WIN)) == 0) {
        *error = "the hotkey \"" + std::string(text) + "\" needs Ctrl, Alt or Win";
        return std::nullopt;
    }
    return hotkey;
}

}  // namespace reopener
