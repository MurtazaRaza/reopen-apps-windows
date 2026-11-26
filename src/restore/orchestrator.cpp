#include "restore/orchestrator.h"

#include <windows.h>

#include <algorithm>
#include <format>
#include <map>
#include <set>

#include "adapters/adapter.h"
#include "capture/capture.h"
#include "capture/process_info.h"
#include "capture/window_enum.h"
#include "capture/window_filter.h"
#include "core/log.h"
#include "core/strutil.h"
#include "restore/desktop_plan.h"
#include "restore/launch_plan.h"
#include "restore/launcher.h"
#include "restore/matcher.h"
#include "restore/window_watcher.h"
#include "vdesk/vdesk_reader.h"

namespace reopener {

namespace {

constexpr DWORD kPollMs = 500;     // rescan at least this often while waiting for windows
constexpr DWORD kStaggerMs = 250;  // between two launches, so they do not all hit the disk at once
constexpr int kLateWaitMs = 30000; // for a window that showed up and was gone by the end

std::string AppName(const AppRecord& app) {
    const size_t slash = app.exe.find_last_of("\\/");
    const std::string name = slash == std::string::npos ? app.exe : app.exe.substr(slash + 1);
    const bool frameHost = ToLowerAscii(name) == "applicationframehost.exe";
    if (!name.empty() && !frameHost) return name;
    return app.aumid.empty() ? std::string("(unknown app)") : app.aumid;
}

bool SameId(const std::string& a, const std::string& b) {
    return ToLowerAscii(a) == ToLowerAscii(b);
}

// One group of commands that is being started and waited for. An app has one, or one per
// window when its adapter opens windows singly.
struct Job {
    size_t app = 0;      // index into the saved snapshot's apps
    size_t outcome = 0;  // index into RestoreReport::apps
    std::vector<LaunchStep> steps;
    std::set<size_t> wanted;  // the saved windows it should bring back
    Timeouts timeouts;
    std::string desktopId;  // keyboard method: the desktop to be on when it starts

    std::set<std::uint32_t> pids;  // what we started
    bool waiting = false;
    int arrived = 0;
    bool timedOut = false;
    std::int64_t launchedAt = 0;
    std::int64_t lastArrivalAt = 0;
    // Per window handle: when it was first seen, and how many times it has been placed
    // (once on sight, once more after the app has settled).
    std::map<std::uint64_t, std::int64_t> firstSeen;
    std::map<std::uint64_t, int> passes;
};

class Restore {
public:
    Restore(const Snapshot& saved, const RestoreOptions& options)
        : saved_(saved), options_(options), config_(ActiveConfig()) {}

    RestoreReport Run();

private:
    bool Included(size_t a, size_t w) const {
        return MatchesOnlyFilter(saved_.apps[a], saved_.apps[a].windows[w], options_.only);
    }
    bool Cancelled() const { return options_.cancel && options_.cancel->load(); }
    void Say(const std::string& line) const {
        if (options_.progress) options_.progress(line);
    }
    std::string JobName(const Job& job) const;
    void ReportCounts();

    void PlanJobs(const Snapshot& live);
    void StartJob(Job& job);
    void Watch(const std::vector<Job*>& active);
    void RunPerDesktop(const Snapshot& live, VirtualDesktopController& desktops);
    bool WaitForLostWindows();
    void LogMissing() const;
    void Summarise();
    void Annotate();

    const Snapshot& saved_;
    const RestoreOptions& options_;
    const std::shared_ptr<const Config> config_;
    std::pair<int, int> lastCounts_{-1, -1};
    std::set<std::uint64_t> announced_;  // windows already handed to their adapter's Arrived
    RestoreReport report_;
    std::vector<Job> jobs_;
    MatchHints hints_;
    WindowWatcher watcher_;
};

// What a job is called in progress lines: the app, or the one window it is opening.
std::string Restore::JobName(const Job& job) const {
    const AppRecord& app = saved_.apps[job.app];
    const bool wholeApp = job.wanted.size() != 1 || app.windows.size() == 1;
    if (wholeApp) return AppName(app);
    return std::format("{} ({})", AppName(app), app.windows[*job.wanted.begin()].title);
}

// A job that is no longer waited for counts in full, whether its windows came or not.
void Restore::ReportCounts() {
    if (!options_.counts || jobs_.empty()) return;
    int done = 0;
    int total = 0;
    for (const Job& job : jobs_) {
        const int wanted = static_cast<int>(job.wanted.size());
        total += wanted;
        if (job.waiting) {
            done += std::min(job.arrived, wanted);
        } else if (job.launchedAt != 0 || job.timedOut) {
            done += wanted;
        }
    }
    if (std::pair(done, total) == lastCounts_) return;
    lastCounts_ = {done, total};
    options_.counts(done, total);
}

void Restore::PlanJobs(const Snapshot& live) {
    const std::vector<AppNeed> needs = FindNeeds(
        saved_, MatchWindows(saved_, live),
        [this](size_t a, size_t w) { return Included(a, w); });
    const Probe probe = SystemProbe();

    for (const AppNeed& need : needs) {
        const AppRecord& app = saved_.apps[need.app];
        LaunchPlan plan = PlanFor(app, need.request, probe, *config_);

        AppOutcome outcome;
        outcome.app = need.app;
        outcome.skipped = plan.skipped;
        outcome.notes = plan.notes;
        for (const LaunchStep& step : plan.steps) outcome.commands.push_back(DescribeStep(step));

        const auto gone = std::find_if(plan.steps.begin(), plan.steps.end(), [&](const LaunchStep& s) {
            return s.kind == LaunchStep::Kind::Process && !probe.fileExists(s.exe);
        });

        if (plan.steps.empty()) {
            const bool running = plan.refusal.empty() && !need.request.open.empty();
            outcome.status = running ? LaunchStatus::AlreadyRunning : LaunchStatus::Refused;
            outcome.detail = running ? "the app is already running with other windows open"
                             : plan.refusal.empty() ? "there is nothing to start"
                                                    : plan.refusal;
        } else if (gone != plan.steps.end()) {
            outcome.status = LaunchStatus::Failed;
            outcome.detail = "its program file is gone (" + gone->exe + ")";
        } else {
            outcome.status = options_.dryRun ? LaunchStatus::WouldLaunch : LaunchStatus::Launched;
            for (LaunchGroup& group : GroupSteps(plan, need.request)) {
                Job job;
                job.app = need.app;
                job.outcome = report_.apps.size();
                job.steps = std::move(group.steps);
                job.wanted.insert(group.windows.begin(), group.windows.end());
                job.timeouts = TimeoutsFor(app, *config_);
                if (options_.appearTimeoutMs > 0) job.timeouts.appearMs = options_.appearTimeoutMs;
                job.timeouts.appearMs = std::max(job.timeouts.appearMs, options_.minAppearTimeoutMs);
                outcome.started.insert(job.wanted.begin(), job.wanted.end());
                outcome.expected += static_cast<int>(job.wanted.size());
                jobs_.push_back(std::move(job));
            }
        }
        report_.apps.push_back(std::move(outcome));
    }
}

void Restore::StartJob(Job& job) {
    AppOutcome& outcome = report_.apps[job.outcome];
    Say("Starting " + JobName(job));
    for (const LaunchStep& step : job.steps) {
        const LaunchResult result = Launch(step);
        if (!result.ok) {
            for (const size_t w : job.wanted) outcome.errors[w] = result.error;
            outcome.detail = result.error;
            return;
        }
        if (result.pid != 0) job.pids.insert(result.pid);
    }
    job.waiting = true;
    job.launchedAt = static_cast<std::int64_t>(GetTickCount64());
    job.lastArrivalAt = job.launchedAt;
}

// Waits until every active job has shown its windows or timed out, placing each window when
// it shows up and once more when its app has had time to settle.
void Restore::Watch(const std::vector<Job*>& active) {
    const auto anyWaiting = [&active] {
        return std::any_of(active.begin(), active.end(), [](const Job* j) { return j->waiting; });
    };

    while (anyWaiting() && !Cancelled()) {
        watcher_.Wait(kPollMs);
        const std::int64_t now = static_cast<std::int64_t>(GetTickCount64());
        const Snapshot live = CaptureSnapshot(/*quiet=*/true);

        // A launcher often hands over to another program. Whatever descends from a process we
        // started belongs to that saved app, whatever its executable is called.
        const ProcessTree tree = ProcessTree::Capture();
        for (const Job& job : jobs_) {
            for (const AppRecord& liveApp : live.apps) {
                for (const std::uint32_t pid : job.pids) {
                    if (tree.IsDescendant(liveApp.pid, pid)) {
                        hints_.adopted[job.app].insert(liveApp.pid);
                    }
                }
            }
        }
        const std::vector<WindowMatch> matches = MatchWindows(saved_, live, hints_);

        std::set<std::pair<size_t, size_t>> toPlace;
        for (Job* job : active) {
            if (!job->waiting) continue;

            int arrived = 0;
            bool allSettled = true;
            for (const WindowMatch& m : matches) {
                if (m.savedApp != job->app || !job->wanted.contains(m.savedWindow)) continue;
                ++arrived;
                const std::uint64_t hwnd = live.apps[m.liveApp].windows[m.liveWindow].hwnd;
                const auto [seen, fresh] = job->firstSeen.try_emplace(hwnd, now);
                if (fresh) {
                    job->lastArrivalAt = now;
                    const AppRecord& app = saved_.apps[m.savedApp];
                    const WindowRecord& window = live.apps[m.liveApp].windows[m.liveWindow];
                    log::Info("{}: window '{}' ({}, {:#x}) taken for '{}'", JobName(*job),
                              window.title, window.cls, hwnd, app.windows[m.savedWindow].title);
                    if (announced_.insert(hwnd).second) {
                        AdapterFor(app).Arrived(app, app.windows[m.savedWindow], hwnd);
                    }
                }

                int& passes = job->passes[hwnd];
                const bool settled = now - seen->second >= job->timeouts.settleMs;
                if (passes == 0 || (passes == 1 && settled)) {
                    toPlace.insert({m.savedApp, m.savedWindow});
                    ++passes;
                }
                if (passes < 2) allSettled = false;
            }
            job->arrived = arrived;

            const int expected = static_cast<int>(job->wanted.size());
            const WaitVerdict verdict = JudgeWait(
                WaitState{expected, arrived, job->launchedAt, job->lastArrivalAt}, job->timeouts,
                now);
            if (verdict == WaitVerdict::TimedOut) {
                job->waiting = false;
                job->timedOut = true;
                log::Warn("{}: gave up waiting, {} of {} window(s) appeared", JobName(*job),
                          arrived, expected);
                Say(std::format("{}: gave up waiting ({} of {} window(s) appeared)", JobName(*job),
                                arrived, expected));
            } else if (verdict == WaitVerdict::Complete && allSettled) {
                job->waiting = false;
            }
        }
        ReportCounts();

        if (!toPlace.empty()) {
            PlaceOptions place;
            place.only = options_.only;
            place.desktopMethod = options_.desktopMethod;
            place.windows = std::move(toPlace);
            place.finalize = false;
            place.hints = hints_;
            RestorePlaceOnly(saved_, place);
        }
    }
}

// The keyboard method cannot move a window once it is open, so each app is started while its
// desktop is on screen and its windows are created there.
void Restore::RunPerDesktop(const Snapshot& live, VirtualDesktopController& desktops) {
    std::vector<std::string> ids;
    for (const DesktopRecord& d : live.desktops) ids.push_back(d.guid);

    // An app goes to the desktop of its frontmost wanted window.
    std::vector<int> savedDesktop(jobs_.size(), -1);
    std::vector<bool> needed(saved_.desktops.size(), false);
    for (size_t j = 0; j < jobs_.size(); ++j) {
        const AppRecord& app = saved_.apps[jobs_[j].app];
        int bestZ = 0;
        for (size_t w = 0; w < app.windows.size(); ++w) {
            const WindowRecord& window = app.windows[w];
            if (!jobs_[j].wanted.contains(w) || window.desktop < 0 ||
                window.desktop >= static_cast<int>(needed.size())) {
                continue;
            }
            if (savedDesktop[j] < 0 || window.z < bestZ) {
                savedDesktop[j] = window.desktop;
                bestZ = window.z;
            }
        }
        if (savedDesktop[j] >= 0) needed[static_cast<size_t>(savedDesktop[j])] = true;
    }

    const DesktopPlan plan = PlanDesktops(saved_.desktops, ids, needed);
    for (int i = 0; i < plan.toCreate; ++i) {
        std::string error;
        const std::optional<GUID> created = desktops.CreateDesktop(&error);
        if (!created) {
            report_.place.desktopError = "could not add a desktop: " + error;
            log::Error("{}", report_.place.desktopError);
            break;
        }
        ids.push_back(ToUtf8(GuidToString(*created)));
    }

    const auto onScreen = [&desktops]() -> std::string {
        const std::optional<GUID> current = desktops.Current();
        return current ? ToUtf8(GuidToString(*current)) : std::string();
    };
    const std::string start = onScreen();

    // Desktops in the order they are visited: the one on screen first, so that an app which
    // belongs there needs no switch at all.
    std::vector<std::string> order;
    for (size_t j = 0; j < jobs_.size(); ++j) {
        const int target = plan.TargetFor(savedDesktop[j]);
        jobs_[j].desktopId = target >= 0 && target < static_cast<int>(ids.size())
                                 ? ids[static_cast<size_t>(target)]
                                 : start;  // unknown or not created: where the screen is now
        const std::string& id = jobs_[j].desktopId;
        const auto same = [&id](const std::string& other) { return SameId(id, other); };
        if (std::none_of(order.begin(), order.end(), same)) {
            if (SameId(id, start)) {
                order.insert(order.begin(), id);
            } else {
                order.push_back(id);
            }
        }
    }

    for (const std::string& id : order) {
        if (Cancelled()) break;
        if (!id.empty() && !SameId(id, onScreen())) {
            const std::optional<GUID> guid = ParseGuid(ToWide(id));
            std::string error;
            if (!guid || !desktops.SwitchTo(*guid, &error)) {
                // Carry on where the screen is: the windows still come back, on this desktop.
                report_.place.desktopError = "could not switch desktops: " + error;
                log::Error("{}", report_.place.desktopError);
            }
        }
        std::vector<Job*> group;
        for (Job& job : jobs_) {
            if (!SameId(job.desktopId, id) || Cancelled()) continue;
            if (!group.empty()) Sleep(kStaggerMs);
            StartJob(job);
            group.push_back(&job);
        }
        Watch(group);
    }

    // A filtered restore leaves the screen where it found it. An unfiltered one is switched
    // to the saved desktop by the final placement pass.
    if (!options_.only.empty() && !start.empty() && !SameId(start, onScreen())) {
        const std::optional<GUID> guid = ParseGuid(ToWide(start));
        std::string error;
        if (guid) desktops.SwitchTo(*guid, &error);
    }
}

// Some apps show a first window and replace it (a start-up window, a session being restored).
// When a window this restore took for a saved one is gone by the end, its job is watched
// again for a while, so that the replacement is placed too. True when anything was waited for.
bool Restore::WaitForLostWindows() {
    std::vector<Job*> again;
    const auto now = static_cast<std::int64_t>(GetTickCount64());
    const int wait = options_.lateWaitMs > 0 ? options_.lateWaitMs : kLateWaitMs;
    for (Job& job : jobs_) {
        if (job.launchedAt == 0 || job.firstSeen.empty()) continue;  // nothing ever showed up
        const bool lost = std::any_of(
            report_.place.outcomes.begin(), report_.place.outcomes.end(), [&job](const PlaceOutcome& o) {
                return o.app == job.app && job.wanted.contains(o.window) &&
                       o.status == PlaceStatus::NotOpen;
            });
        if (!lost) continue;
        job.waiting = true;
        job.timedOut = false;
        job.firstSeen.clear();
        job.passes.clear();
        job.launchedAt = now;
        job.lastArrivalAt = now;
        job.timeouts.appearMs = wait;
        job.timeouts.quietMs = wait;
        again.push_back(&job);
        log::Warn("{}: a window it showed is gone; waiting up to {} s for the one that replaces it",
                  JobName(job), wait / 1000);
    }
    if (again.empty()) return false;
    Say(std::format("Waiting up to {} s for {} app(s) whose first window closed again", wait / 1000,
                    again.size()));
    Watch(again);
    return true;
}

// For the log: what the programs of windows that did not come back have open now, and why
// each of those was not taken.
void Restore::LogMissing() const {
    std::set<std::string> exes;
    for (const PlaceOutcome& o : report_.place.outcomes) {
        if (o.status != PlaceStatus::NotOpen && o.status != PlaceStatus::Failed) continue;
        const AppRecord& app = saved_.apps[o.app];
        log::Warn("not back: {} '{}' ({}) {}", AppName(app), app.windows[o.window].title,
                  app.windows[o.window].cls, o.detail);
        if (!app.exe.empty()) exes.insert(ToLowerAscii(app.exe));
    }
    if (exes.empty()) return;

    VirtualDesktopReader desktops;
    std::map<DWORD, std::string> exeOf;
    for (const LiveWindow& w : EnumerateTopLevelWindows(desktops)) {
        if (!w.facts.visible) continue;
        auto it = exeOf.find(w.pid);
        if (it == exeOf.end()) it = exeOf.emplace(w.pid, ToLowerAscii(ToUtf8(QueryProcess(w.pid).exePath))).first;
        if (!exes.contains(it->second)) continue;
        log::Warn("  its program has: '{}' ({}, {:#x}): {}", ToUtf8(w.facts.title), ToUtf8(w.facts.cls),
                  reinterpret_cast<std::uintptr_t>(w.hwnd), RejectName(w.reject));
    }
}

// Folds what each job saw into its app's outcome.
void Restore::Summarise() {
    std::map<size_t, int> startedJobs;
    for (const Job& job : jobs_) {
        AppOutcome& outcome = report_.apps[job.outcome];
        outcome.arrived += job.arrived;
        outcome.timedOut |= job.timedOut;
        if (job.launchedAt != 0) ++startedJobs[job.outcome];
    }
    if (options_.dryRun) return;
    // An app counts as started when at least one of its commands ran.
    for (size_t i = 0; i < report_.apps.size(); ++i) {
        AppOutcome& outcome = report_.apps[i];
        if (outcome.status == LaunchStatus::Launched && startedJobs[i] == 0 &&
            !outcome.errors.empty()) {
            outcome.status = LaunchStatus::Failed;
        }
    }
}

// Explains, on each window, what the launch step did or did not do for it.
void Restore::Annotate() {
    std::map<size_t, const AppOutcome*> byApp;
    for (const AppOutcome& outcome : report_.apps) byApp[outcome.app] = &outcome;

    for (PlaceOutcome& window : report_.place.outcomes) {
        const auto found = byApp.find(window.app);
        if (found == byApp.end()) continue;
        const AppOutcome& app = *found->second;
        const bool started = app.started.contains(window.window);
        const auto note = app.notes.find(window.window);
        const auto skipped = app.skipped.find(window.window);
        const auto error = app.errors.find(window.window);

        // A window this run brought back was put in place as it showed up, so the final pass
        // finds it where it belongs.
        if (started && app.status == LaunchStatus::Launched &&
            (window.status == PlaceStatus::InPlace || window.status == PlaceStatus::Moved)) {
            window.status = PlaceStatus::Reopened;
            if (note != app.notes.end()) window.detail = note->second;
            continue;
        }
        if (window.status != PlaceStatus::NotOpen) continue;

        if (skipped != app.skipped.end()) {
            window.detail = "not reopened: " + skipped->second;
        } else if (error != app.errors.end()) {
            window.status = PlaceStatus::Failed;
            window.detail = "it could not be started: " + error->second;
        } else if (!started) {
            // Its app was planned but no command covers this window.
            if (app.status == LaunchStatus::Failed) {
                window.status = PlaceStatus::Failed;
                window.detail = "its app could not be started: " + app.detail;
            } else {
                window.detail = "not reopened: " + app.detail;
            }
        } else if (app.status == LaunchStatus::WouldLaunch) {
            window.status = PlaceStatus::WouldLaunch;
            if (note != app.notes.end()) window.detail = note->second;
        } else if (app.status == LaunchStatus::Failed) {
            window.status = PlaceStatus::Failed;
            window.detail = "its app could not be started: " + app.detail;
        } else {
            window.status = PlaceStatus::Failed;
            window.detail = "its app was started but this window did not appear";
        }
    }
}

RestoreReport Restore::Run() {
    const Snapshot live = CaptureSnapshot();
    PlanJobs(live);

    PlaceOptions place;
    place.dryRun = options_.dryRun;
    place.only = options_.only;
    place.desktopMethod = options_.desktopMethod;

    if (!options_.dryRun && !jobs_.empty()) {
        ReportCounts();
        VirtualDesktopController desktops(options_.desktopMethod);
        if (desktops.Method() == DesktopMethod::Keyboard) {
            RunPerDesktop(live, desktops);
        } else {
            // Everything starts where the screen is; each window is moved to its desktop as
            // soon as it shows up.
            std::vector<Job*> all;
            for (Job& job : jobs_) {
                if (Cancelled()) break;
                if (!all.empty()) Sleep(kStaggerMs);
                StartJob(job);
                all.push_back(&job);
            }
            Watch(all);
        }
    }

    if (Cancelled()) {
        report_.cancelled = true;
        log::Warn("restore cancelled");
        return std::move(report_);
    }

    if (options_.counts && !options_.dryRun && !jobs_.empty() && lastCounts_.second > 0) {
        options_.counts(lastCounts_.second, lastCounts_.second);
    }

    // One pass over everything: windows that were open all along, final stacking order, the
    // desktop on screen and focus.
    place.hints = hints_;
    const std::string desktopError = report_.place.desktopError;
    report_.place = RestorePlaceOnly(saved_, place);
    if (!options_.dryRun && !Cancelled() && WaitForLostWindows() && !Cancelled()) {
        place.hints = hints_;
        report_.place = RestorePlaceOnly(saved_, place);
    }
    if (Cancelled()) {
        report_.cancelled = true;
        log::Warn("restore cancelled");
        return std::move(report_);
    }
    if (report_.place.desktopError.empty()) report_.place.desktopError = desktopError;
    Summarise();
    Annotate();
    if (!options_.dryRun) LogMissing();

    log::Info("restore{}: {} app(s) started, {} already running, {} not started, {} failed to "
              "start",
              options_.dryRun ? " (dry run)" : "",
              report_.Count(options_.dryRun ? LaunchStatus::WouldLaunch : LaunchStatus::Launched),
              report_.Count(LaunchStatus::AlreadyRunning), report_.Count(LaunchStatus::Refused),
              report_.Count(LaunchStatus::Failed));
    return std::move(report_);
}

}  // namespace

size_t RestoreReport::Count(LaunchStatus status) const {
    return static_cast<size_t>(std::count_if(
        apps.begin(), apps.end(), [status](const AppOutcome& a) { return a.status == status; }));
}

RestoreReport RestoreAll(const Snapshot& saved, const RestoreOptions& options) {
    return Restore(saved, options).Run();
}

}  // namespace reopener
