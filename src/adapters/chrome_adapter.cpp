#include "adapters/chrome_adapter.h"

#include <cctype>
#include <map>
#include <set>

#include "core/strutil.h"

namespace reopener {

namespace {

using Json = nlohmann::ordered_json;

constexpr char kUserDataSwitch[] = "--user-data-dir";

// Chrome builds a window's ID from folder names with everything but letters, digits and dots
// removed: "Profile 2" becomes "Profile2".
std::string Squeeze(std::string_view name) {
    std::string out;
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '.') out.push_back(c);
    }
    return out;
}

// The last dot-separated piece of a window ID, which is the profile; empty for the bare
// product name, which stands for the default profile.
std::string ProfilePiece(const std::string& windowId) {
    const size_t dot = windowId.rfind('.');
    return dot == std::string::npos ? std::string() : windowId.substr(dot + 1);
}

// A window of an installed web app, which Chrome's session restore does not bring back.
bool IsWebApp(const std::string& windowId) {
    return windowId.find("._crx_") != std::string::npos;
}

// Where a Chrome channel keeps its profiles, under %LOCALAPPDATA%.
std::string DefaultUserData(const std::string& windowId, const std::string& localAppData) {
    static const std::pair<const char*, const char*> kChannels[] = {
        {"chromecanary", "Google\\Chrome SxS"},
        {"chromebeta", "Google\\Chrome Beta"},
        {"chromedev", "Google\\Chrome Dev"},
        {"chrome", "Google\\Chrome"},
    };
    const std::string product = ToLowerAscii(windowId.substr(0, windowId.find('.')));
    for (const auto& [name, folder] : kChannels) {
        if (product == name) return localAppData + "\\" + folder + "\\User Data";
    }
    return localAppData + "\\Google\\Chrome\\User Data";
}

}  // namespace

std::string ChromeProfileFolder(const std::string& windowId, const std::string& localState) {
    if (windowId.empty()) return {};
    const std::string piece = ProfilePiece(windowId);
    if (piece.empty()) return "Default";

    const Json root = Json::parse(localState, nullptr, /*allow_exceptions=*/false);
    if (root.is_object()) {
        const auto profile = root.find("profile");
        if (profile != root.end() && profile->is_object()) {
            const auto cache = profile->find("info_cache");
            if (cache != profile->end() && cache->is_object()) {
                for (const auto& [folder, info] : cache->items()) {
                    if (ToLowerAscii(Squeeze(folder)) == ToLowerAscii(piece)) return folder;
                }
            }
        }
    }

    // No list to look in: undo the squeeze for the names Chrome itself gives profiles.
    const std::string lower = ToLowerAscii(piece);
    if (lower == "default") return "Default";
    if (lower.rfind("profile", 0) == 0 && lower.size() > 7 &&
        lower.find_first_not_of("0123456789", 7) == std::string::npos) {
        return "Profile " + piece.substr(7);
    }
    return {};
}

bool ChromeShowsPickerAtStartup(const std::string& localState) {
    const Json root = Json::parse(localState, nullptr, /*allow_exceptions=*/false);
    if (!root.is_object()) return false;
    const auto profile = root.find("profile");
    if (profile == root.end() || !profile->is_object()) return false;

    // With a single profile there is nothing to pick.
    const auto cache = profile->find("info_cache");
    if (cache == profile->end() || !cache->is_object() || cache->size() < 2) return false;
    // The setting is on until the user unticks "Show on startup".
    const auto show = profile->find("show_picker_on_startup");
    return show == profile->end() || !show->is_boolean() || show->get<bool>();
}

bool ChromeAdapter::Claims(const AppRecord& app) const {
    return ToLowerAscii(FileNameOf(app.exe)) == "chrome.exe";
}

void ChromeAdapter::Capture(AppRecord& app) const {
    // Of everything Chrome was started with, only a non-standard profile location matters.
    const std::string userData = ArgValue(app.launch.args, kUserDataSwitch);
    app.launch.args.clear();
    if (!userData.empty()) app.launch.args.push_back(std::string(kUserDataSwitch) + "=" + userData);
}

MatchOpinion ChromeAdapter::Match(const AppRecord&, const WindowRecord& saved, const AppRecord&,
                                  const WindowRecord& live) const {
    if (saved.aumid.empty() || live.aumid.empty()) return {};
    // Same profile says little, every window of the profile has it; another profile rules
    // the pairing out.
    return {ToLowerAscii(saved.aumid) != ToLowerAscii(live.aumid), 0};
}

LaunchPlan ChromeAdapter::PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                                     const Probe& probe) const {
    LaunchPlan plan;
    if (app.elevated) {
        plan.refusal = "it runs as administrator";
        return plan;
    }
    if (app.exe.empty()) {
        plan.refusal = "its program could not be identified";
        return plan;
    }
    const std::string userData = ArgValue(app.launch.args, kUserDataSwitch);

    std::vector<size_t> wanted;
    for (const size_t w : request.missing) {
        if (IsWebApp(app.windows[w].aumid)) {
            plan.skipped[w] = "windows of installed web apps are not reopened";
        } else {
            wanted.push_back(w);
        }
    }
    if (wanted.empty()) return plan;

    LaunchStep base;
    base.exe = app.exe;
    if (!userData.empty()) base.args.push_back(std::string(kUserDataSwitch) + "=" + userData);

    // What Chrome was found to do (version 157, tried in a scratch data folder):
    //  - started with --restore-last-session it reopens the windows and tabs it had when it
    //    last exited, whatever its "on startup" setting says;
    //  - started with a profile named, it reopens that profile only;
    //  - started with no profile named, it reopens every profile that was open, unless its
    //    profile picker is set to show at start-up, in which case it shows that and nothing else;
    //  - a profile opened in a Chrome that is already running gets a New Tab window, never
    //    its session.
    if (!request.open.empty()) {
        for (const size_t w : wanted) {
            plan.skipped[w] = "Chrome is running, and it only reopens windows when it starts";
        }
        return plan;
    }

    std::map<std::string, std::vector<size_t>> byProfile;  // window ID -> missing windows
    std::string anyId;
    for (const size_t w : wanted) {
        byProfile[app.windows[w].aumid].push_back(w);
        if (anyId.empty()) anyId = app.windows[w].aumid;
    }
    const std::string dataDir =
        userData.empty() ? DefaultUserData(anyId, probe.localAppData) : userData;
    const std::string localState = probe.readFile(dataDir + "\\Local State");

    LaunchStep step = base;
    step.windows = wanted;
    if (byProfile.size() > 1 && ChromeShowsPickerAtStartup(localState)) {
        // Only one profile can come back. Take the one with the most windows that can be named.
        const std::vector<size_t>* best = nullptr;
        std::string bestFolder;
        for (const auto& [windowId, windows] : byProfile) {
            const std::string folder = ChromeProfileFolder(windowId, localState);
            if (!folder.empty() && (!best || windows.size() > best->size())) {
                best = &windows;
                bestFolder = folder;
            }
        }
        if (best) {
            step.windows = *best;
            step.args.push_back("--profile-directory=" + bestFolder);
            for (const auto& [windowId, windows] : byProfile) {
                if (&windows == best) continue;
                for (const size_t w : windows) {
                    plan.skipped[w] =
                        "Chrome shows its profile picker at start-up, so only one profile's "
                        "windows can be reopened (untick \"Show on startup\" in the picker to "
                        "get them all)";
                }
            }
        }
    } else if (byProfile.size() == 1) {
        // Naming the profile keeps the picker away and leaves other profiles closed.
        const std::string folder = ChromeProfileFolder(byProfile.begin()->first, localState);
        if (!folder.empty()) step.args.push_back("--profile-directory=" + folder);
    }
    step.args.push_back("--restore-last-session");
    plan.steps.push_back(std::move(step));
    return plan;
}

Timeouts ChromeAdapter::GetTimeouts(const AppRecord&) const {
    Timeouts timeouts;
    timeouts.settleMs = 2000;  // Chrome puts its windows where it last had them, a moment later
    return timeouts;
}

}  // namespace reopener
