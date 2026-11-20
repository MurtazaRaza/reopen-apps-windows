#include "core/config.h"

#include <windows.h>

#include <cmath>
#include <format>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>

#include <nlohmann/json.hpp>

#include "core/log.h"
#include "core/paths.h"
#include "core/strutil.h"

namespace reopener {

namespace {

using Json = nlohmann::json;

std::string Lower(std::string_view s) {
    std::string out = ToLowerAscii(s);
    for (char& c : out) {
        if (c == '/') c = '\\';
    }
    while (out.size() > 1 && out.back() == '\\') out.pop_back();
    return out;
}

std::string FileName(std::string_view path) {
    const size_t slash = path.find_last_of("\\/");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

// "%LOCALAPPDATA%\Programs\x.exe" and the like.
std::string Expand(const std::string& text) {
    if (text.find('%') == std::string::npos) return text;
    const std::wstring wide = ToWide(text);
    const DWORD needed = ExpandEnvironmentStringsW(wide.c_str(), nullptr, 0);
    if (needed == 0) return text;
    std::wstring out(needed, L'\0');
    const DWORD written = ExpandEnvironmentStringsW(wide.c_str(), out.data(), needed);
    if (written == 0 || written > needed) return text;
    out.resize(written - 1);
    return ToUtf8(out);
}

std::optional<std::string> String(const Json& j, const char* key, const std::string& where,
                                  std::vector<std::string>* problems) {
    const auto it = j.find(key);
    if (it == j.end()) return std::nullopt;
    if (!it->is_string()) {
        problems->push_back(std::format("{}\"{}\" must be text", where, key));
        return std::nullopt;
    }
    return it->get<std::string>();
}

std::vector<std::string> Strings(const Json& j, const char* key, const std::string& where,
                                 std::vector<std::string>* problems) {
    std::vector<std::string> out;
    const auto it = j.find(key);
    if (it == j.end()) return out;
    if (!it->is_array()) {
        problems->push_back(std::format("{}\"{}\" must be a list of text", where, key));
        return out;
    }
    for (const Json& item : *it) {
        if (item.is_string()) {
            out.push_back(item.get<std::string>());
        } else {
            problems->push_back(std::format("{}\"{}\" must hold only text", where, key));
        }
    }
    return out;
}

// A number of seconds within [lo, hi], as milliseconds.
std::optional<int> Seconds(const Json& j, const char* key, double lo, double hi,
                           const std::string& where, std::vector<std::string>* problems) {
    const auto it = j.find(key);
    if (it == j.end()) return std::nullopt;
    if (!it->is_number()) {
        problems->push_back(std::format("{}\"{}\" must be a number of seconds", where, key));
        return std::nullopt;
    }
    const double seconds = it->get<double>();
    if (!(seconds >= lo && seconds <= hi)) {
        problems->push_back(std::format("{}\"{}\" must be from {} to {} seconds", where, key, lo, hi));
        return std::nullopt;
    }
    return static_cast<int>(std::lround(seconds * 1000.0));
}

void WarnUnknown(const Json& j, const std::set<std::string>& known, const std::string& where,
                 std::vector<std::string>* problems) {
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (!known.contains(it.key())) {
            problems->push_back(std::format("{}\"{}\" is not a setting; ignored", where, it.key()));
        }
    }
}

std::optional<AppRule> ParseRule(const Json& j, size_t index, std::vector<std::string>* problems) {
    const std::string where = std::format("apps[{}]: ", index);
    if (!j.is_object()) {
        problems->push_back(where + "must be an object");
        return std::nullopt;
    }
    WarnUnknown(j, {"match", "exclude", "timeoutSeconds", "settleSeconds", "launch"}, where,
                problems);

    AppRule rule;
    rule.match = String(j, "match", where, problems).value_or("");
    if (rule.match.empty()) {
        problems->push_back(where + "needs \"match\": the program's file name, path or app ID");
        return std::nullopt;
    }
    if (const auto it = j.find("exclude"); it != j.end()) {
        if (it->is_boolean()) {
            rule.exclude = it->get<bool>();
        } else {
            problems->push_back(where + "\"exclude\" must be true or false");
        }
    }
    rule.appearTimeoutMs = Seconds(j, "timeoutSeconds", 1, 3600, where, problems);
    rule.settleMs = Seconds(j, "settleSeconds", 0, 60, where, problems);

    if (const auto it = j.find("launch"); it != j.end()) {
        if (!it->is_object()) {
            problems->push_back(where + "\"launch\" must be an object with \"exe\"");
        } else {
            const std::string inner = where + "launch: ";
            WarnUnknown(*it, {"exe", "args", "cwd"}, inner, problems);
            CustomLaunch launch;
            launch.exe = Expand(String(*it, "exe", inner, problems).value_or(""));
            for (const std::string& arg : Strings(*it, "args", inner, problems)) {
                launch.args.push_back(Expand(arg));
            }
            launch.cwd = Expand(String(*it, "cwd", inner, problems).value_or(""));
            if (launch.exe.empty()) {
                problems->push_back(inner + "needs \"exe\"");
            } else {
                rule.launch = std::move(launch);
            }
        }
    }
    return rule;
}

std::mutex g_mutex;
std::shared_ptr<const Config> g_config;

std::shared_ptr<const Config> LoadFromDisk(std::vector<std::string>* problems) {
    const std::filesystem::path path = ConfigPath();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return std::make_shared<const Config>();
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        problems->push_back("config.json could not be read");
        return std::make_shared<const Config>();
    }
    std::ostringstream text;
    text << in.rdbuf();
    auto config = std::make_shared<const Config>(ParseConfig(text.str(), problems));
    for (const std::string& problem : *problems) log::Warn("config.json: {}", problem);
    return config;
}

}  // namespace

Config ParseConfig(std::string_view text, std::vector<std::string>* problems) {
    std::vector<std::string> ignored;
    if (!problems) problems = &ignored;

    Config config;
    Json j;
    try {
        j = Json::parse(text, nullptr, /*allow_exceptions=*/true, /*ignore_comments=*/true);
    } catch (const Json::exception& e) {
        problems->push_back(std::string("not valid JSON: ") + e.what());
        return config;
    }
    if (!j.is_object()) {
        problems->push_back("must hold a JSON object");
        return config;
    }
    WarnUnknown(j, {"hotkey", "hotkeyAction", "denyArgs", "explorerTabs", "apps"}, "", problems);
    if (const auto it = j.find("explorerTabs"); it != j.end()) {
        if (it->is_boolean()) {
            config.explorerTabs = it->get<bool>();
        } else {
            problems->push_back("\"explorerTabs\" must be true or false");
        }
    }

    config.hotkey = String(j, "hotkey", "", problems).value_or("");
    if (const auto action = String(j, "hotkeyAction", "", problems)) {
        const std::string lower = ToLowerAscii(*action);
        if (lower == "restart" || lower == "shutdown" || lower == "signout") {
            config.hotkeyAction = lower;
        } else {
            problems->push_back("\"hotkeyAction\" must be \"restart\", \"shutdown\" or \"signout\"");
        }
    }
    for (std::string& arg : Strings(j, "denyArgs", "", problems)) {
        // Leading dashes are not part of a switch's name.
        while (!arg.empty() && (arg.front() == '-' || arg.front() == '/')) arg.erase(0, 1);
        if (!arg.empty()) config.denyArgs.push_back(ToLowerAscii(arg));
    }
    if (const auto it = j.find("apps"); it != j.end()) {
        if (!it->is_array()) {
            problems->push_back("\"apps\" must be a list");
        } else {
            for (size_t i = 0; i < it->size(); ++i) {
                if (std::optional<AppRule> rule = ParseRule((*it)[i], i, problems)) {
                    config.apps.push_back(std::move(*rule));
                }
            }
        }
    }
    return config;
}

bool RuleMatches(const AppRule& rule, const AppRecord& app) {
    const std::string match = Lower(rule.match);
    if (match.empty()) return false;
    if (!app.exe.empty()) {
        if (match == Lower(app.exe)) return true;
        if (match.find('\\') == std::string::npos && match == Lower(FileName(app.exe))) return true;
    }
    return !app.aumid.empty() && match == ToLowerAscii(app.aumid);
}

const AppRule* FindRule(const Config& config, const AppRecord& app) {
    for (const AppRule& rule : config.apps) {
        if (RuleMatches(rule, app)) return &rule;
    }
    return nullptr;
}

std::filesystem::path ConfigPath() { return DataDir() / L"config.json"; }

std::string ConfigTemplate() {
    return R"({
  // Reopener settings. Changes take effect the next time the tray menu is opened.
  // See the README for every setting.

  // A key that opens the "reopen" dialog from anywhere, such as "Ctrl+Alt+R". Empty: none.
  "hotkey": "",
  // What that dialog offers: "restart", "shutdown" or "signout".
  "hotkeyAction": "restart",

  // More command-line switches never to save, on top of the built-in ones (tokens,
  // passwords and the like). A switch is dropped when its name contains one of these.
  "denyArgs": [],

  // true: reopen every tab of an Explorer window, not only the one that was showing. That
  // tab then comes last. Uses an undocumented Explorer command, so it is off by default.
  "explorerTabs": false,

  // Rules for single apps. "match" is the program's file name, its full path, or its app ID.
  //   { "match": "Docker Desktop.exe", "exclude": true }
  //   { "match": "SourceTree.exe", "timeoutSeconds": 60, "settleSeconds": 5 }
  //   { "match": "myapp.exe", "launch": { "exe": "C:\\Tools\\myapp.exe", "args": ["--restore"] } }
  "apps": []
}
)";
}

std::shared_ptr<const Config> ActiveConfig() {
    std::lock_guard lock(g_mutex);
    if (!g_config) {
        std::vector<std::string> problems;
        g_config = LoadFromDisk(&problems);
    }
    return g_config;
}

std::vector<std::string> ReloadConfig() {
    std::vector<std::string> problems;
    std::shared_ptr<const Config> fresh = LoadFromDisk(&problems);
    std::lock_guard lock(g_mutex);
    g_config = std::move(fresh);
    return problems;
}

}  // namespace reopener
