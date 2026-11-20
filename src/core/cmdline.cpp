#include "core/cmdline.h"

#include <windows.h>

#include <shellapi.h>

#include <array>

#include "core/strutil.h"

namespace reopener {

namespace {

constexpr std::array<std::string_view, 16> kSecretNeedles = {
    "token",      "password",   "passwd",     "secret",  "apikey",        "api-key",
    "api_key",    "credential", "sessionid",  "session-id", "session_id", "bearer",
    "authorization", "authkey", "auth-key",   "auth_key",
};

bool IsSwitch(std::string_view arg) {
    if (arg.size() < 2) return false;
    return arg[0] == '-' || arg[0] == '/';
}

}  // namespace

std::vector<std::wstring> SplitCommandLine(const std::wstring& commandLine) {
    std::vector<std::wstring> out;
    if (commandLine.empty()) return out;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(commandLine.c_str(), &argc);
    if (!argv) return out;
    out.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) out.emplace_back(argv[i]);
    LocalFree(argv);
    return out;
}

bool IsSecretSwitch(std::string_view arg, const std::vector<std::string>& extra) {
    if (!IsSwitch(arg)) return false;

    std::string_view name = arg;
    while (!name.empty() && (name.front() == '-' || name.front() == '/')) name.remove_prefix(1);
    if (const size_t eq = name.find('='); eq != std::string_view::npos) name = name.substr(0, eq);

    const std::string lower = ToLowerAscii(name);
    for (std::string_view needle : kSecretNeedles) {
        if (lower.find(needle) != std::string::npos) return true;
    }
    for (const std::string& needle : extra) {
        if (!needle.empty() && lower.find(needle) != std::string::npos) return true;
    }
    return false;
}

SanitizedArgs SanitizeArgs(const std::vector<std::string>& args,
                           const std::vector<std::string>& extra) {
    SanitizedArgs result;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (!IsSecretSwitch(arg, extra)) {
            result.kept.push_back(arg);
            continue;
        }
        ++result.dropped;
        // "--token abc": the value is the next argument unless that is itself a switch.
        const bool inlineValue = arg.find('=') != std::string::npos;
        if (!inlineValue && i + 1 < args.size() && !IsSwitch(args[i + 1])) {
            ++result.dropped;
            ++i;
        }
    }
    return result;
}

}  // namespace reopener
