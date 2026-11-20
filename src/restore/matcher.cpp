#include "restore/matcher.h"

#include <algorithm>
#include <cstdlib>

#include "adapters/adapter.h"
#include "core/geometry.h"
#include "core/strutil.h"

namespace reopener {

namespace {

constexpr int kScoreSameHandle = 1000;
constexpr int kScoreExactTitle = 100;
constexpr int kScoreNormalizedTitle = 90;
constexpr int kScoreTitleSegments = 60;  // scaled by TitleSimilarity
constexpr int kScoreSameArgs = 40;
// Falls off with distance. An unmoved window must outrank a title that shares nothing but the
// product name (half of a two-segment title, 30 points), which every window of the app does.
constexpr int kScoreRect = 35;
constexpr int kScoreSameDesktop = 10;
constexpr int kScoreSameShow = 5;

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

bool StartsWith(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

bool EndsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

std::string FileNameLower(std::string_view path) {
    const size_t slash = path.find_last_of("\\/");
    return ToLowerAscii(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

// Splits on the separators apps put between document, project and product names.
std::vector<std::string> TitleSegments(std::string_view title) {
    static constexpr std::string_view kSeparators[] = {" - ", " \xE2\x80\x93 ", " \xE2\x80\x94 ",
                                                       " | "};
    std::vector<std::string> segments;
    const std::string lower = ToLowerAscii(title);
    std::string_view rest = lower;
    while (true) {
        size_t best = std::string_view::npos;
        size_t bestLength = 0;
        for (std::string_view separator : kSeparators) {
            const size_t at = rest.find(separator);
            if (at < best) {
                best = at;
                bestLength = separator.size();
            }
        }
        const std::string_view piece = Trim(rest.substr(0, best));
        if (!piece.empty()) segments.emplace_back(piece);
        if (best == std::string_view::npos) break;
        rest.remove_prefix(best + bestLength);
    }
    return segments;
}

}  // namespace

std::string AppKey(const AppRecord& app) {
    if (!app.aumid.empty() && FileNameLower(app.exe) == "applicationframehost.exe") {
        return "aumid:" + ToLowerAscii(app.aumid);
    }
    if (!app.exe.empty()) return ToLowerAscii(app.exe);
    if (!app.aumid.empty()) return "aumid:" + ToLowerAscii(app.aumid);
    return {};
}

std::string NormalizeClass(std::string_view cls) {
    // WPF: HwndWrapper[App.exe;;0f3a...-guid] -> HwndWrapper[App.exe
    if (StartsWith(cls, "HwndWrapper[")) {
        const size_t semicolon = cls.find(';');
        return std::string(cls.substr(0, semicolon));
    }
    // MFC: Afx:00400000:b:00010003:00000006:0a1b2c3d -> Afx
    if (StartsWith(cls, "Afx:")) return "Afx";
    // Windows Forms: WindowsForms10.Window.8.app.0.141b42a_r6_ad1 -> WindowsForms10.Window.8
    if (StartsWith(cls, "WindowsForms")) {
        const size_t app = cls.find(".app.");
        return std::string(cls.substr(0, app));
    }
    return std::string(cls);
}

std::string NormalizeTitle(std::string_view title) {
    static constexpr std::string_view kMarkers[] = {"*", "\xE2\x97\x8F", "\xE2\x80\xA2"};

    std::string_view s = Trim(title);
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (std::string_view marker : kMarkers) {
            if (StartsWith(s, marker)) {
                s = Trim(s.substr(marker.size()));
                stripped = true;
            }
            if (EndsWith(s, marker)) {
                s = Trim(s.substr(0, s.size() - marker.size()));
                stripped = true;
            }
        }
    }
    return ToLowerAscii(s);
}

double TitleSimilarity(std::string_view a, std::string_view b) {
    const std::vector<std::string> left = TitleSegments(a);
    std::vector<std::string> right = TitleSegments(b);
    if (left.empty() || right.empty()) return 0.0;

    const size_t larger = std::max(left.size(), right.size());
    size_t shared = 0;
    for (const std::string& segment : left) {
        const auto it = std::find(right.begin(), right.end(), segment);
        if (it != right.end()) {
            ++shared;
            right.erase(it);  // each segment counts once
        }
    }
    return static_cast<double>(shared) / static_cast<double>(larger);
}

int ScoreWindow(const WindowRecord& saved, const WindowRecord& live, const MatchContext& context) {
    if (NormalizeClass(saved.cls) != NormalizeClass(live.cls)) return -1;

    int score = 0;
    if (context.sameProcess && saved.hwnd != 0 && saved.hwnd == live.hwnd) {
        score += kScoreSameHandle;
    }
    if (context.sameArgs) score += kScoreSameArgs;

    if (saved.title == live.title) {
        score += kScoreExactTitle;
    } else if (NormalizeTitle(saved.title) == NormalizeTitle(live.title)) {
        score += kScoreNormalizedTitle;
    } else {
        score += static_cast<int>(kScoreTitleSegments * TitleSimilarity(saved.title, live.title));
    }

    // Apps that restore their own positions land close to where they were.
    const int distance = EdgeDistance(saved.normalRect, live.normalRect);
    score += std::max(0, kScoreRect - distance / 8);

    if (saved.desktop >= 0 && saved.desktop == live.desktop) score += kScoreSameDesktop;
    if (saved.show == live.show) score += kScoreSameShow;
    return score;
}

bool SameApp(const AppRecord& saved, const AppRecord& live) {
    const std::string key = AppKey(saved);
    if (!key.empty() && key == AppKey(live)) return true;
    return !saved.aumid.empty() && ToLowerAscii(saved.aumid) == ToLowerAscii(live.aumid);
}

std::vector<WindowMatch> MatchWindows(const Snapshot& saved, const Snapshot& live,
                                      const MatchHints& hints) {
    const bool sameSession =
        !saved.logonSession.id.empty() && saved.logonSession.id == live.logonSession.id;

    struct Candidate {
        WindowMatch match;
        int zGap = 0;
    };
    std::vector<Candidate> candidates;

    for (size_t sa = 0; sa < saved.apps.size(); ++sa) {
        const AppRecord& savedApp = saved.apps[sa];
        const AppAdapter& adapter = AdapterFor(savedApp);
        const auto adoptedIt = hints.adopted.find(sa);
        const std::set<std::uint32_t>* adopted =
            adoptedIt == hints.adopted.end() ? nullptr : &adoptedIt->second;

        for (size_t la = 0; la < live.apps.size(); ++la) {
            const AppRecord& liveApp = live.apps[la];
            const bool isAdopted = adopted && liveApp.pid != 0 && adopted->contains(liveApp.pid);
            if (!isAdopted && !SameApp(savedApp, liveApp)) continue;

            MatchContext context;
            context.sameProcess = sameSession && savedApp.pid != 0 && savedApp.pid == liveApp.pid;
            context.sameArgs = savedApp.launch.known && liveApp.launch.known &&
                               !savedApp.launch.args.empty() &&
                               savedApp.launch.args == liveApp.launch.args;

            for (size_t sw = 0; sw < savedApp.windows.size(); ++sw) {
                for (size_t lw = 0; lw < liveApp.windows.size(); ++lw) {
                    const WindowRecord& savedWindow = savedApp.windows[sw];
                    const WindowRecord& liveWindow = liveApp.windows[lw];
                    const int score = ScoreWindow(savedWindow, liveWindow, context);
                    if (score < 0) continue;

                    // The adapter knows what the window holds. It is not asked about a
                    // window that is provably the same one: that window may have moved on
                    // to another folder or project and is still the one that was saved.
                    const bool sameWindow = context.sameProcess && savedWindow.hwnd != 0 &&
                                            savedWindow.hwnd == liveWindow.hwnd;
                    MatchOpinion opinion;
                    if (!sameWindow) {
                        opinion = adapter.Match(savedApp, savedWindow, liveApp, liveWindow);
                    }
                    if (opinion.veto) continue;
                    candidates.push_back(Candidate{
                        WindowMatch{sa, sw, la, lw, score + opinion.bonus},
                        std::abs(savedApp.windows[sw].z - liveApp.windows[lw].z)});
                }
            }
        }
    }

    // Best score first; equal scores prefer windows at a similar depth, then input order, so
    // the result is deterministic.
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.match.score != b.match.score) return a.match.score > b.match.score;
        if (a.zGap != b.zGap) return a.zGap < b.zGap;
        if (a.match.savedApp != b.match.savedApp) return a.match.savedApp < b.match.savedApp;
        if (a.match.savedWindow != b.match.savedWindow) {
            return a.match.savedWindow < b.match.savedWindow;
        }
        if (a.match.liveApp != b.match.liveApp) return a.match.liveApp < b.match.liveApp;
        return a.match.liveWindow < b.match.liveWindow;
    });

    std::vector<std::vector<bool>> savedUsed(saved.apps.size());
    for (size_t i = 0; i < saved.apps.size(); ++i) savedUsed[i].resize(saved.apps[i].windows.size());
    std::vector<std::vector<bool>> liveUsed(live.apps.size());
    for (size_t i = 0; i < live.apps.size(); ++i) liveUsed[i].resize(live.apps[i].windows.size());

    std::vector<WindowMatch> result;
    for (const Candidate& c : candidates) {
        const WindowMatch& m = c.match;
        if (savedUsed[m.savedApp][m.savedWindow] || liveUsed[m.liveApp][m.liveWindow]) continue;
        savedUsed[m.savedApp][m.savedWindow] = true;
        liveUsed[m.liveApp][m.liveWindow] = true;
        result.push_back(m);
    }
    return result;
}

}  // namespace reopener
