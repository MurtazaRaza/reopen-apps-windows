#include "adapters/explorer_adapter.h"

#include <windows.h>

#include <ole2.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <exdisp.h>
#include <propvarutil.h>
#include <shlguid.h>
#include <wrl/client.h>

#include <algorithm>
#include <format>

#include "core/config.h"
#include "core/log.h"
#include "core/strutil.h"

namespace reopener {

namespace {

using Microsoft::WRL::ComPtr;

constexpr int kSameFolderBonus = 80;
constexpr char kFolderClass[] = "CabinetWClass";

// The folder a tab shows, as a name the shell can open again.
std::string TabFolder(IShellBrowser* browser) {
    ComPtr<IShellView> view;
    if (FAILED(browser->QueryActiveShellView(&view)) || !view) return {};
    ComPtr<IFolderView> folderView;
    if (FAILED(view.As(&folderView))) return {};
    ComPtr<IPersistFolder2> folder;
    if (FAILED(folderView->GetFolder(IID_PPV_ARGS(&folder))) || !folder) return {};

    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(folder->GetCurFolder(&pidl)) || !pidl) return {};
    wchar_t* name = nullptr;
    std::string result;
    if (SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_DESKTOPABSOLUTEPARSING, &name)) && name) {
        result = ToUtf8(name);
    }
    CoTaskMemFree(name);
    CoTaskMemFree(pidl);
    return result;
}

// Explorer's own "new tab" command, as its menu sends it. Found by trying it on build 26200;
// it needs no key presses and no focus.
constexpr WPARAM kNewTabCommand = 0xA21B;
constexpr DWORD kTabWaitMs = 5000;

struct Tab {
    ComPtr<IWebBrowser2> browser;
    IUnknown* identity = nullptr;  // for telling tabs apart; not owned
};

// Every tab the shell lists for one top-level window.
std::vector<Tab> TabsOf(HWND top) {
    std::vector<Tab> tabs;
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows)))) {
        return tabs;
    }
    long count = 0;
    if (FAILED(windows->get_Count(&count))) return tabs;
    for (long i = 0; i < count; ++i) {
        VARIANT index;
        VariantInit(&index);
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<IDispatch> item;
        if (windows->Item(index, &item) != S_OK || !item) continue;
        ComPtr<IWebBrowser2> browser;
        if (FAILED(item.As(&browser))) continue;
        SHANDLE_PTR handle = 0;
        if (FAILED(browser->get_HWND(&handle)) || reinterpret_cast<HWND>(handle) != top) continue;
        ComPtr<IUnknown> identity;
        browser.As(&identity);
        tabs.push_back(Tab{browser, identity.Get()});
    }
    return tabs;
}

// Points a tab at a folder, by item ID list, which also works for places such as This PC.
bool Navigate(IWebBrowser2* browser, const std::string& folder) {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHParseDisplayName(ToWide(folder).c_str(), nullptr, &pidl, 0, nullptr)) || !pidl) {
        return false;
    }
    VARIANT target;
    VariantInit(&target);
    HRESULT hr = InitVariantFromBuffer(pidl, ILGetSize(pidl), &target);
    CoTaskMemFree(pidl);
    if (FAILED(hr)) return false;
    VARIANT empty;
    VariantInit(&empty);
    hr = browser->Navigate2(&target, &empty, &empty, &empty, &empty);
    VariantClear(&target);
    return SUCCEEDED(hr);
}

}  // namespace

std::vector<std::string> ExplorerTabPlan(const WindowRecord& window,
                                         const std::function<bool(const std::string&)>& folderExists) {
    const auto tabs = window.data.find("tabs");
    if (tabs == window.data.end() || !tabs->is_array() || tabs->size() < 2) return {};
    const std::string showing = ExplorerFolder(window);
    if (showing.empty()) return {};
    const int active = window.data.value("active", -1);
    const size_t skip = active >= 0 && static_cast<size_t>(active) < tabs->size()
                            ? static_cast<size_t>(active)
                            : 0;  // ExplorerFolder's choice too

    std::vector<std::string> plan;
    for (size_t i = 0; i < tabs->size(); ++i) {
        const auto& entry = (*tabs)[i];
        if (i == skip || !entry.is_string()) continue;
        const std::string folder = entry.get<std::string>();
        if (!folder.empty() && folderExists(folder)) plan.push_back(folder);
    }
    if (plan.empty()) return {};
    plan.push_back(showing);
    return plan;
}

bool OpenExplorerTabs(std::uint64_t hwnd, const std::vector<std::string>& plan) {
    const HWND top = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(hwnd));
    if (plan.size() < 2) return true;

    // A window that has only just appeared may not be listed yet.
    std::vector<Tab> tabs;
    const ULONGLONG listed = GetTickCount64() + kTabWaitMs;
    while ((tabs = TabsOf(top)).empty() && GetTickCount64() < listed) Sleep(100);
    if (tabs.size() != 1) {
        log::Warn("explorer tabs: the new window has {} tabs, expected 1; none added", tabs.size());
        return false;
    }

    ComPtr<IWebBrowser2> selected = tabs[0].browser;
    Navigate(selected.Get(), plan[0]);
    for (size_t i = 1; i < plan.size(); ++i) {
        std::vector<IUnknown*> known;
        for (const Tab& tab : TabsOf(top)) known.push_back(tab.identity);
        PostMessageW(top, WM_COMMAND, kNewTabCommand, 0);

        ComPtr<IWebBrowser2> added;
        const ULONGLONG deadline = GetTickCount64() + kTabWaitMs;
        while (!added && GetTickCount64() < deadline) {
            Sleep(100);
            for (const Tab& tab : TabsOf(top)) {
                if (std::find(known.begin(), known.end(), tab.identity) == known.end()) {
                    added = tab.browser;
                }
            }
        }
        if (!added) {
            // The tab on screen is the last one that was added: give it the folder that was
            // showing, so the window still looks as it did.
            log::Warn("explorer tabs: Explorer did not add tab {} of {}", i + 1, plan.size());
            Navigate(selected.Get(), plan.back());
            return false;
        }
        selected = added;
        if (!Navigate(selected.Get(), plan[i])) {
            log::Warn("explorer tabs: could not open {}", plan[i]);
        }
    }
    log::Info("explorer tabs: {} tabs reopened", plan.size());
    return true;
}

std::map<std::uint64_t, ExplorerTabs> QueryExplorerWindows() {
    std::map<std::uint64_t, ExplorerTabs> result;

    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows)))) {
        return result;
    }
    long count = 0;
    if (FAILED(windows->get_Count(&count))) return result;

    // The shell lists one entry per tab. All tabs of a window report the same top-level
    // handle; the tab on screen is the one whose own child window comes first.
    for (long i = 0; i < count; ++i) {
        VARIANT index;
        VariantInit(&index);
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<IDispatch> item;
        if (windows->Item(index, &item) != S_OK || !item) continue;

        ComPtr<IWebBrowserApp> app;
        if (FAILED(item.As(&app))) continue;
        SHANDLE_PTR handle = 0;
        if (FAILED(app->get_HWND(&handle)) || handle == 0) continue;
        const HWND top = reinterpret_cast<HWND>(handle);

        ComPtr<IServiceProvider> services;
        ComPtr<IShellBrowser> browser;
        if (FAILED(item.As(&services)) ||
            FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
            !browser) {
            continue;
        }
        const std::string folder = TabFolder(browser.Get());
        if (folder.empty()) continue;  // still loading, or not a folder view

        HWND tabWindow = nullptr;
        browser->GetWindow(&tabWindow);
        const HWND activeTab = FindWindowExW(top, nullptr, L"ShellTabWindowClass", nullptr);

        ExplorerTabs& tabs = result[static_cast<std::uint64_t>(handle)];
        if (tabWindow && tabWindow == activeTab) {
            tabs.active = static_cast<int>(tabs.folders.size());
        }
        tabs.folders.push_back(folder);
    }

    for (auto& [handle, tabs] : result) {
        // A window without tab windows (older builds) has exactly one folder.
        if (tabs.active < 0 && tabs.folders.size() == 1) tabs.active = 0;
    }
    return result;
}

std::string ExplorerFolder(const WindowRecord& window) {
    const auto tabs = window.data.find("tabs");
    if (tabs == window.data.end() || !tabs->is_array() || tabs->empty()) return {};
    const int active = window.data.value("active", -1);
    const size_t index =
        active >= 0 && static_cast<size_t>(active) < tabs->size() ? static_cast<size_t>(active) : 0;
    const auto& entry = (*tabs)[index];
    return entry.is_string() ? entry.get<std::string>() : std::string();
}

bool ExplorerAdapter::Claims(const AppRecord& app) const {
    return ToLowerAscii(FileNameOf(app.exe)) == "explorer.exe";
}

void ExplorerAdapter::Record(WindowRecord& window, const ExplorerTabs& tabs) {
    window.data["tabs"] = tabs.folders;
    window.data["active"] = tabs.active;
}

void ExplorerAdapter::Capture(AppRecord& app) const {
    // Nothing in Explorer's own command line says which folders are open.
    app.launch.args.clear();
    app.launch.droppedArgs = 0;

    bool anyFolderWindow = false;
    for (const WindowRecord& window : app.windows) anyFolderWindow |= window.cls == kFolderClass;
    if (!anyFolderWindow) return;

    const std::map<std::uint64_t, ExplorerTabs> open = QueryExplorerWindows();
    for (WindowRecord& window : app.windows) {
        const auto found = open.find(window.hwnd);
        if (found != open.end()) Record(window, found->second);
    }
}

MatchOpinion ExplorerAdapter::Match(const AppRecord&, const WindowRecord& saved,
                                    const AppRecord&, const WindowRecord& live) const {
    const std::string savedFolder = ExplorerFolder(saved);
    const std::string liveFolder = ExplorerFolder(live);
    // A window that has only just opened has no folder yet; it is judged like any other.
    if (savedFolder.empty() || liveFolder.empty()) return {};
    if (NormalizePath(savedFolder) == NormalizePath(liveFolder)) return {false, kSameFolderBonus};
    return {true, 0};
}

LaunchPlan ExplorerAdapter::PlanLaunch(const AppRecord& app, const LaunchRequest& request,
                                       const Probe& probe) const {
    LaunchPlan plan;
    if (app.exe.empty()) {
        plan.refusal = "its program could not be identified";
        return plan;
    }

    for (const size_t w : request.missing) {
        const WindowRecord& window = app.windows[w];
        const std::string folder = ExplorerFolder(window);
        if (folder.empty()) {
            plan.skipped[w] = window.cls == kFolderClass
                                  ? "the folder it showed was not recorded"
                                  : "this kind of Explorer window cannot be reopened";
            continue;
        }
        if (!probe.folderExists(folder)) {
            plan.skipped[w] = "its folder is not available (" + folder + ")";
            continue;
        }

        // explorer.exe with a folder opens a new window on it, in the running shell.
        LaunchStep step;
        step.exe = app.exe;
        step.args = {folder};
        step.windows = {w};
        plan.steps.push_back(std::move(step));

        const size_t tabs = window.data.value("tabs", nlohmann::ordered_json::array()).size();
        if (tabs > 1 && ActiveConfig()->explorerTabs) {
            const size_t back = ExplorerTabPlan(window, probe.folderExists).size();
            const size_t lost = back == 0 ? tabs - 1 : tabs - back;
            const int active = window.data.value("active", 0);
            std::string note;
            if (lost == 1) note = "1 tab not reopened: its folder is gone";
            if (lost > 1) note = std::format("{} tabs not reopened: their folders are gone", lost);
            if (back > 0 && active != static_cast<int>(tabs) - 1) {
                if (!note.empty()) note += "; ";
                note += "the tab that was showing is now the last";
            }
            if (!note.empty()) plan.notes[w] = note;
        } else if (tabs > 1) {
            plan.notes[w] = std::format("{} other tab{} not reopened", tabs - 1,
                                        tabs == 2 ? " was" : "s were");
        }
    }
    return plan;
}

void ExplorerAdapter::Arrived(const AppRecord&, const WindowRecord& saved, std::uint64_t hwnd) const {
    if (!ActiveConfig()->explorerTabs) return;
    const std::vector<std::string> plan = ExplorerTabPlan(saved, SystemProbe().folderExists);
    if (!plan.empty()) OpenExplorerTabs(hwnd, plan);
}

}  // namespace reopener
