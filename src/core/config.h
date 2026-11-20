#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/snapshot.h"

namespace reopener {

// A command that replaces what an app's adapter would start.
struct CustomLaunch {
    std::string exe;
    std::vector<std::string> args;
    std::string cwd;  // empty: the program's own folder

    bool operator==(const CustomLaunch&) const = default;
};

// What config.json says about one app.
struct AppRule {
    // Which app: its executable's file name ("Code.exe"), its full path, or its app user model
    // ID. Compared without case.
    std::string match;
    bool exclude = false;  // never saved, started or moved
    std::optional<int> appearTimeoutMs;  // wait this long for its first window
    std::optional<int> settleMs;         // leave a new window alone this long before placing it again
    std::optional<CustomLaunch> launch;

    bool operator==(const AppRule&) const = default;
};

struct Config {
    // A global hotkey that opens the confirm dialog, such as "Ctrl+Alt+R". Empty: none.
    std::string hotkey;
    std::string hotkeyAction = "restart";  // "restart", "shutdown" or "signout"
    // More switch names to drop from saved command lines, on top of the built-in ones. A switch
    // is dropped when its name contains one of these, compared without case.
    std::vector<std::string> denyArgs;
    // Reopen every tab of an Explorer window, not only the one that was showing. Off by
    // default: it relies on an undocumented Explorer command.
    bool explorerTabs = false;
    std::vector<AppRule> apps;

    bool operator==(const Config&) const = default;
};

// Reads config.json text. Anything wrong is described in `problems`, one line each; what can
// be used is still used, and a file that is not JSON at all gives the defaults.
Config ParseConfig(std::string_view text, std::vector<std::string>* problems);

// The first rule that names this app, or null.
const AppRule* FindRule(const Config& config, const AppRecord& app);
bool RuleMatches(const AppRule& rule, const AppRecord& app);

std::filesystem::path ConfigPath();  // <data folder>\config.json

// What a new config.json starts as.
std::string ConfigTemplate();

// The settings in use, read from ConfigPath() the first time they are asked for. Missing
// file: the defaults.
std::shared_ptr<const Config> ActiveConfig();

// Reads the file again. Returns what was wrong with it, if anything; problems are also logged.
std::vector<std::string> ReloadConfig();

}  // namespace reopener
