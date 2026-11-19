#include "core/strutil.h"

#include <windows.h>

namespace reopener {

std::string ToUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len,
                        nullptr, nullptr);
    return out;
}

std::wstring ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int len =
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

std::string ToLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::wstring Truncate(std::wstring_view s, size_t maxChars) {
    if (s.size() <= maxChars) return std::wstring(s);
    if (maxChars == 0) return {};
    size_t keep = maxChars - 1;
    // Do not end on the first half of a surrogate pair.
    if (keep > 0 && s[keep - 1] >= 0xD800 && s[keep - 1] <= 0xDBFF) --keep;
    std::wstring out(s.substr(0, keep));
    out.push_back(L'…');
    return out;
}

}  // namespace reopener
