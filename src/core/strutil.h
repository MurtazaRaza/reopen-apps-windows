#pragma once

#include <string>
#include <string_view>

namespace reopener {

std::string ToUtf8(std::wstring_view wide);
std::wstring ToWide(std::string_view utf8);

std::string ToLowerAscii(std::string_view s);

// Cuts to at most maxChars UTF-16 units without splitting a surrogate pair, appending an
// ellipsis when something was removed.
std::wstring Truncate(std::wstring_view s, size_t maxChars);

}  // namespace reopener
