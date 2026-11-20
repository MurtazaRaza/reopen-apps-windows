#include "adapters/generic_adapter.h"

#include <cctype>

#include "core/strutil.h"

namespace reopener {

namespace {

// Squirrel installs each version in its own "app-1.2.3" folder.
bool IsSquirrelVersionDir(const std::string& name) {
    return name.size() > 4 && ToLowerAscii(name.substr(0, 4)) == "app-" &&
           std::isdigit(static_cast<unsigned char>(name[4])) != 0;
}

}  // namespace

bool IsPackagedApp(const AppRecord& app) {
    // A packaged app's ID is "<package family>!<app>". Other apps may set any ID they like
    // on their windows, so the ID alone does not decide it.
    if (app.aumid.find('!') == std::string::npos) return false;
    const std::string exe = ToLowerAscii(app.exe);
    return FileNameOf(exe) == "applicationframehost.exe" ||
           exe.find("\\windowsapps\\") != std::string::npos;
}

LaunchPlan GenericAdapter::PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                                      const Probe& probe) const {
    LaunchPlan plan;
    // Starting a running app again does not bring back the windows it has closed; most apps
    // just raise the window they have.
    if (!request.open.empty()) return plan;

    const std::string exeName = FileNameOf(app.exe);
    const std::string exeDir = FolderOf(app.exe);
    const std::string name = ToLowerAscii(exeName);

    if (app.elevated) {
        plan.refusal = "it runs as administrator";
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

    const std::string parentName = FileNameOf(exeDir);
    const std::string grandparent = FolderOf(exeDir);

    if (name == "docker desktop.exe" && ToLowerAscii(parentName) == "frontend") {
        // Docker Desktop's window belongs to a helper process that its backend starts with
        // internal arguments. The program one folder up is what the Start menu runs; it opens
        // the window whether or not the backend is already running.
        const std::string entry = grandparent + "\\" + exeName;
        if (probe.fileExists(entry)) {
            step.exe = entry;
            step.args.clear();
            step.cwd.clear();
        }
    } else if (IsSquirrelVersionDir(parentName)) {
        // Squirrel keeps a small launcher next to the version folders that starts the newest
        // one, so an update between save and restore does not bring back the old version.
        const std::string stub = grandparent + "\\" + exeName;
        if (probe.fileExists(stub)) {
            step.exe = stub;
            if (NormalizePath(step.cwd) == NormalizePath(exeDir)) step.cwd.clear();
        }
    }

    plan.steps.push_back(std::move(step));
    return plan;
}

}  // namespace reopener
