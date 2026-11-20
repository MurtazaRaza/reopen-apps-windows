#include "shell/preview.h"

#include <windows.h>

#include <algorithm>
#include <format>
#include <map>
#include <mutex>
#include <set>

#include "core/strutil.h"
#include "restore/launch_plan.h"

namespace reopener {

namespace {

std::string FileStem(const std::string& path) {
    std::string name = FileNameOf(path);
    if (name.size() > 4 && ToLowerAscii(name.substr(name.size() - 4)) == ".exe") {
        name.resize(name.size() - 4);
    }
    return name;
}

// The FileDescription in a program's version resource.
std::string Description(const std::string& exe) {
    const std::wstring path = ToWide(exe);
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (size == 0) return {};
    std::vector<std::byte> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};

    struct Translation {
        WORD language;
        WORD codePage;
    };
    Translation* translations = nullptr;
    UINT length = 0;
    std::vector<std::wstring> keys;
    if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                       reinterpret_cast<void**>(&translations), &length)) {
        for (UINT i = 0; i < length / sizeof(Translation); ++i) {
            keys.push_back(std::format(L"\\StringFileInfo\\{:04x}{:04x}\\FileDescription",
                                       translations[i].language, translations[i].codePage));
        }
    }
    keys.push_back(L"\\StringFileInfo\\040904b0\\FileDescription");
    keys.push_back(L"\\StringFileInfo\\040904e4\\FileDescription");
    for (const std::wstring& key : keys) {
        wchar_t* text = nullptr;
        UINT chars = 0;
        if (VerQueryValueW(data.data(), key.c_str(), reinterpret_cast<void**>(&text), &chars) &&
            text && chars > 1) {
            std::wstring value(text);
            while (!value.empty() && value.back() == L' ') value.pop_back();
            if (!value.empty()) return ToUtf8(value);
        }
    }
    return {};
}

void Add(std::vector<PreviewEntry>& group, const std::string& name, int windows,
         const std::string& reason = {}) {
    if (windows <= 0) return;
    for (PreviewEntry& entry : group) {
        if (entry.name == name && entry.reason == reason) {
            entry.windows += windows;
            return;
        }
    }
    group.push_back(PreviewEntry{name, windows, reason});
}

std::string Item(const PreviewEntry& entry) {
    return entry.windows > 1 ? std::format("{} ({})", entry.name, entry.windows) : entry.name;
}

std::string Join(const std::vector<PreviewEntry>& group) {
    std::string out;
    for (const PreviewEntry& entry : group) {
        if (!out.empty()) out += ", ";
        out += Item(entry);
    }
    return out;
}

}  // namespace

std::string FriendlyAppName(const AppRecord& app) {
    static std::mutex mutex;
    static std::map<std::string, std::string> cache;

    const std::string file = ToLowerAscii(FileNameOf(app.exe));
    if (file == "explorer.exe") return "File Explorer";
    if (app.exe.empty() || file == "applicationframehost.exe") {
        if (app.aumid.empty()) return "(unknown app)";
        std::string id = app.aumid.substr(0, app.aumid.find('_'));
        if (const size_t dot = id.rfind('.'); dot != std::string::npos) id = id.substr(dot + 1);
        return id;
    }

    std::lock_guard lock(mutex);
    if (const auto it = cache.find(app.exe); it != cache.end()) return it->second;
    std::string name = Description(app.exe);
    if (name.empty()) name = FileStem(app.exe);
    cache.emplace(app.exe, name);
    return name;
}

ExitPreview PreviewExit(const Snapshot& snapshot, const Probe& probe, const Config& config,
                        const AppNamer& nameOf) {
    ExitPreview preview;
    std::set<int> desktops;
    bool unknownDesktop = false;

    for (const AppRecord& app : snapshot.apps) {
        if (app.windows.empty()) continue;
        const std::string name = nameOf(app);
        const int count = static_cast<int>(app.windows.size());

        LaunchRequest request;
        for (size_t w = 0; w < app.windows.size(); ++w) request.missing.push_back(w);
        const LaunchPlan plan =
            app.elevated ? LaunchPlan{.refusal = "it runs as administrator"}
                         : PlanFor(app, request, probe, config);

        if (plan.steps.empty()) {
            Add(preview.notReopened, name, count,
                plan.refusal.empty() ? std::string("there is nothing to start") : plan.refusal);
            continue;
        }

        const AppRule* rule = FindRule(config, app);
        const bool deep = (rule && rule->launch) || AdapterFor(app).Name() != std::string("generic");
        int back = 0;
        for (size_t w = 0; w < app.windows.size(); ++w) {
            const auto skipped = plan.skipped.find(w);
            if (skipped != plan.skipped.end()) {
                Add(preview.notReopened, name, 1, skipped->second);
                continue;
            }
            ++back;
            const int desktop = app.windows[w].desktop;
            if (desktop >= 0) {
                desktops.insert(desktop);
            } else {
                unknownDesktop = true;
            }
        }
        Add(deep ? preview.reopened : preview.started, name, back);
        preview.windows += back;
    }
    preview.desktops = static_cast<int>(desktops.size());
    if (preview.desktops == 0 && unknownDesktop) preview.desktops = 1;
    return preview;
}

std::string PreviewHeadline(const ExitPreview& preview) {
    if (preview.windows == 0) return "None of the open windows can be reopened.";
    const std::string windows =
        preview.windows == 1 ? std::string("1 window") : std::format("{} windows", preview.windows);
    const std::string desktops =
        preview.desktops > 1 ? std::format(" on {} desktops", preview.desktops) : std::string();
    return std::format("Reopen {}{} when you sign back in?", windows, desktops);
}

std::string PreviewBody(const ExitPreview& preview) {
    std::string out;
    if (!preview.reopened.empty()) out += "Reopened as they were:  " + Join(preview.reopened) + "\n";
    if (!preview.started.empty()) out += "Started again and placed:  " + Join(preview.started) + "\n";
    if (!preview.notReopened.empty()) {
        out += "Not reopened:\n";
        for (const PreviewEntry& entry : preview.notReopened) {
            out += "    " + Item(entry) + ": " + entry.reason + "\n";
        }
    }
    if (!out.empty() && out.back() == '\n') out.pop_back();
    return out;
}

Notice SummariseRestore(const Snapshot& saved, const RestoreReport& report, const AppNamer& nameOf) {
    if (report.cancelled) {
        return {"Restore cancelled", "Windows that were already placed stay where they are."};
    }
    const PlaceReport& place = report.place;
    const size_t total = place.outcomes.size();
    if (total == 0) return {"Nothing to reopen", "The saved layout has no windows."};

    size_t back = 0;
    std::vector<std::string> missing;
    for (const PlaceOutcome& o : place.outcomes) {
        if (o.status == PlaceStatus::Reopened || o.status == PlaceStatus::Moved ||
            o.status == PlaceStatus::InPlace) {
            ++back;
            continue;
        }
        const std::string name = nameOf(saved.apps[o.app]);
        if (std::find(missing.begin(), missing.end(), name) == missing.end()) missing.push_back(name);
    }

    Notice notice;
    if (back == total) {
        notice.title = total == 1 ? std::string("1 window reopened")
                                  : std::format("All {} windows reopened", total);
    } else {
        notice.title = std::format("{} of {} windows reopened", back, total);
    }
    if (missing.empty()) {
        notice.text = "Everything is where it was.";
    } else {
        notice.text = "Not reopened: ";
        for (size_t i = 0; i < missing.size(); ++i) {
            if (i > 0) notice.text += ", ";
            notice.text += missing[i];
        }
        notice.text += ".";
    }
    if (!place.desktopError.empty()) notice.text += " Virtual desktops: " + place.desktopError + ".";
    return notice;
}

}  // namespace reopener
