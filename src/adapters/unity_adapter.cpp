#include "adapters/unity_adapter.h"

#include <windows.h>

#include "core/strutil.h"

namespace reopener {

namespace {

constexpr int kSameProjectBonus = 80;

}  // namespace

std::string UnityProjectFromArgs(const std::vector<std::string>& args) {
    return ArgValue(args, "-projectPath");
}

std::string UnityProject(const AppRecord& app) {
    const auto found = app.adapterData.find("projectPath");
    return found != app.adapterData.end() && found->is_string() ? found->get<std::string>()
                                                                : std::string();
}

bool UnityAdapter::Claims(const AppRecord& app) const {
    return ToLowerAscii(FileNameOf(app.exe)) == "unity.exe";
}

void UnityAdapter::Strip(AppRecord& app, bool cwdIsProject) {
    std::string project = UnityProjectFromArgs(app.launch.args);
    if (project.empty() && cwdIsProject) project = app.launch.cwd;

    app.launch.args.clear();
    if (!project.empty()) {
        app.adapterData["projectPath"] = project;
        app.launch.args = {"-projectPath", project};
    }
}

void UnityAdapter::Capture(AppRecord& app) const {
    bool cwdIsProject = false;
    if (!app.launch.cwd.empty()) {
        const DWORD attributes =
            GetFileAttributesW(ToWide(app.launch.cwd + "\\ProjectSettings").c_str());
        cwdIsProject = attributes != INVALID_FILE_ATTRIBUTES &&
                       (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    Strip(app, cwdIsProject);
}

MatchOpinion UnityAdapter::Match(const AppRecord& savedApp, const WindowRecord&,
                                 const AppRecord& liveApp, const WindowRecord&) const {
    const std::string saved = UnityProject(savedApp);
    const std::string live = UnityProject(liveApp);
    if (saved.empty() || live.empty()) return {};
    if (NormalizePath(saved) == NormalizePath(live)) return {false, kSameProjectBonus};
    return {true, 0};  // another project's editor
}

LaunchPlan UnityAdapter::PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                                    const Probe& probe) const {
    LaunchPlan plan;
    if (!request.open.empty()) return plan;  // this project's editor is running

    const std::string project = UnityProject(app);
    if (app.elevated) {
        plan.refusal = "it runs as administrator";
    } else if (app.exe.empty()) {
        plan.refusal = "its program could not be identified";
    } else if (project.empty()) {
        plan.refusal = "the project it had open was not recorded";
    } else if (!probe.folderExists(project)) {
        plan.refusal = "its project folder is gone (" + project + ")";
    } else {
        // The saved program is the editor of one exact Unity version, which is the version
        // the project wants. Unity restores its own scene and layout.
        LaunchStep step;
        step.exe = app.exe;
        step.args = {"-projectPath", project};
        plan.steps.push_back(std::move(step));
    }
    return plan;
}

Timeouts UnityAdapter::GetTimeouts(const AppRecord&) const {
    Timeouts timeouts;
    timeouts.appearMs = 10 * 60 * 1000;  // a project import can take this long
    timeouts.settleMs = 3000;            // the editor applies its own layout after it appears
    return timeouts;
}

}  // namespace reopener
