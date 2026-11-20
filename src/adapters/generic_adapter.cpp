#include "adapters/generic_adapter.h"

#include <windows.h>

#include <cctype>

#include "core/strutil.h"

namespace reopener {

namespace {

struct PathParts {
    std::string dir;   // without the trailing separator
    std::string name;  // last component
};

PathParts SplitPath(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    if (slash == std::string::npos) return {std::string(), path};
    return {path.substr(0, slash), path.substr(slash + 1)};
}

// Squirrel installs each version in its own "app-1.2.3" folder.
bool IsSquirrelVersionDir(const std::string& name) {
    return name.size() > 4 && ToLowerAscii(name.substr(0, 4)) == "app-" &&
           std::isdigit(static_cast<unsigned char>(name[4])) != 0;
}

}  // namespace

Probe SystemProbe() {
    Probe probe;
    probe.fileExists = [](const std::string& path) {
        const DWORD attributes = GetFileAttributesW(ToWide(path).c_str());
        return attributes != INVALID_FILE_ATTRIBUTES &&
               (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    };
    return probe;
}

bool IsPackagedApp(const AppRecord& app) {
    // A packaged app's ID is "<package family>!<app>". Other apps may set any ID they like
    // on their windows, so the ID alone does not decide it.
    if (app.aumid.find('!') == std::string::npos) return false;
    const std::string exe = ToLowerAscii(app.exe);
    return SplitPath(exe).name == "applicationframehost.exe" ||
           exe.find("\\windowsapps\\") != std::string::npos;
}

LaunchPlan GenericAdapter::PlanLaunch(const AppRecord& app, const Probe& probe) const {
    LaunchPlan plan;
    const PathParts exe = SplitPath(app.exe);
    const std::string name = ToLowerAscii(exe.name);

    if (app.elevated) {
        plan.refusal = "it runs as administrator";
        return plan;
    }
    // Starting these the plain way gives the wrong result: explorer.exe opens a window on the
    // default folder, and a Unity editor started by the Hub carries Hub-only arguments.
    if (name == "explorer.exe") {
        plan.refusal = "File Explorer windows need their own adapter, which is not built yet";
        return plan;
    }
    if (name == "unity.exe") {
        plan.refusal = "Unity editors need their own adapter, which is not built yet";
        return plan;
    }

    LaunchStep step;
    if (IsPackagedApp(app)) {
        step.kind = LaunchStep::Kind::PackagedApp;
        step.aumid = app.aumid;
        // A store app's frame belongs to ApplicationFrameHost; that process's arguments are
        // not the app's.
        if (name != "applicationframehost.exe") step.args = app.launch.args;
        plan.steps.push_back(std::move(step));
        return plan;
    }
    if (app.exe.empty()) {
        plan.refusal = "its program could not be identified";
        return plan;
    }

    step.exe = app.exe;
    step.args = app.launch.args;
    step.cwd = app.launch.cwd;

    const PathParts parent = SplitPath(exe.dir);
    const std::string parentName = ToLowerAscii(parent.name);

    if (name == "docker desktop.exe" && parentName == "frontend") {
        // Docker Desktop's window belongs to a helper process that its backend starts with
        // internal arguments. The program one folder up is what the Start menu runs; it opens
        // the window whether or not the backend is already running.
        const std::string entry = parent.dir + "\\" + exe.name;
        if (probe.fileExists(entry)) {
            step.exe = entry;
            step.args.clear();
            step.cwd.clear();
        }
    } else if (IsSquirrelVersionDir(parent.name)) {
        // Squirrel keeps a small launcher next to the version folders that starts the newest
        // one, so an update between save and restore does not bring back the old version.
        const std::string stub = parent.dir + "\\" + exe.name;
        if (probe.fileExists(stub)) {
            step.exe = stub;
            if (ToLowerAscii(step.cwd) == ToLowerAscii(exe.dir)) step.cwd.clear();
        }
    }

    plan.steps.push_back(std::move(step));
    return plan;
}

const AppAdapter& AdapterFor(const AppRecord& app) {
    static const GenericAdapter generic;
    static const AppAdapter* const kAdapters[] = {&generic};  // most specific first
    for (const AppAdapter* adapter : kAdapters) {
        if (adapter->Claims(app)) return *adapter;
    }
    return generic;
}

}  // namespace reopener
