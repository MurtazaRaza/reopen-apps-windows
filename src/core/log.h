#pragma once

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace reopener::log {

enum class Level { Debug, Info, Warn, Error };

// Opens <dir>\reopener.log for appending, rotating it to reopener.1.log past 1 MB.
// Until Init is called, messages are dropped.
void Init(const std::filesystem::path& dir);

void Write(Level level, std::string_view message);

template <class... Args>
void Debug(std::format_string<Args...> fmt, Args&&... args) {
    Write(Level::Debug, std::format(fmt, std::forward<Args>(args)...));
}
template <class... Args>
void Info(std::format_string<Args...> fmt, Args&&... args) {
    Write(Level::Info, std::format(fmt, std::forward<Args>(args)...));
}
template <class... Args>
void Warn(std::format_string<Args...> fmt, Args&&... args) {
    Write(Level::Warn, std::format(fmt, std::forward<Args>(args)...));
}
template <class... Args>
void Error(std::format_string<Args...> fmt, Args&&... args) {
    Write(Level::Error, std::format(fmt, std::forward<Args>(args)...));
}

}  // namespace reopener::log
