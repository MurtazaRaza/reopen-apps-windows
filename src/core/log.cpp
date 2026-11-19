#include "core/log.h"

#include <windows.h>

#include <mutex>
#include <system_error>

namespace reopener::log {

namespace {

constexpr std::uintmax_t kMaxLogBytes = 1024 * 1024;

std::mutex g_mutex;
HANDLE g_file = INVALID_HANDLE_VALUE;

const char* LevelName(Level level) {
    switch (level) {
        case Level::Debug: return "DEBUG";
        case Level::Info: return "INFO ";
        case Level::Warn: return "WARN ";
        case Level::Error: return "ERROR";
    }
    return "?    ";
}

}  // namespace

void Init(const std::filesystem::path& dir) {
    std::lock_guard lock(g_mutex);
    if (g_file != INVALID_HANDLE_VALUE) return;

    const std::filesystem::path current = dir / L"reopener.log";
    std::error_code ec;
    if (std::filesystem::exists(current, ec) &&
        std::filesystem::file_size(current, ec) > kMaxLogBytes) {
        std::filesystem::rename(current, dir / L"reopener.1.log", ec);
    }

    g_file = CreateFileW(current.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void Write(Level level, std::string_view message) {
    std::lock_guard lock(g_mutex);
    if (g_file == INVALID_HANDLE_VALUE) return;

    SYSTEMTIME t;
    GetLocalTime(&t);
    const std::string line =
        std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03} [{}] {} {}\r\n", t.wYear, t.wMonth,
                    t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentProcessId(),
                    LevelName(level), message);
    DWORD written = 0;
    WriteFile(g_file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}

}  // namespace reopener::log
