#include "capture/monitors.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <map>

namespace reopener {

namespace {

struct TargetNames {
    std::wstring devicePath;
    std::wstring friendlyName;
};

// Maps GDI source names (\\.\DISPLAY1) to the physical monitor behind them. The GDI name is
// handed out per boot; the monitor device path identifies the actual panel.
std::map<std::wstring, TargetNames> QueryDisplayTargets() {
    std::map<std::wstring, TargetNames> result;

    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 pathCount = 0;
        UINT32 modeCount = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) !=
            ERROR_SUCCESS) {
            return result;
        }
        paths.resize(pathCount);
        modes.resize(modeCount);
        const LONG rc = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                                           &modeCount, modes.data(), nullptr);
        if (rc == ERROR_SUCCESS) {
            paths.resize(pathCount);
            break;
        }
        paths.clear();
        if (rc != ERROR_INSUFFICIENT_BUFFER) return result;
    }

    for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = path.sourceInfo.adapterId;
        source.header.id = path.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;

        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        target.header.size = sizeof(target);
        target.header.adapterId = path.targetInfo.adapterId;
        target.header.id = path.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&target.header) != ERROR_SUCCESS) continue;

        result[source.viewGdiDeviceName] =
            TargetNames{target.monitorDevicePath, target.monitorFriendlyDeviceName};
    }
    return result;
}

BOOL CALLBACK MonitorProc(HMONITOR handle, HDC, LPRECT, LPARAM param) {
    auto* out = reinterpret_cast<std::vector<MonitorInfo>*>(param);

    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(handle, &info)) return TRUE;

    MonitorInfo m;
    m.handle = handle;
    m.device = info.szDevice;
    m.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    m.bounds = info.rcMonitor;
    m.work = info.rcWork;

    UINT dpiX = 96;
    UINT dpiY = 96;
    if (SUCCEEDED(GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) m.dpi = dpiX;

    out->push_back(std::move(m));
    return TRUE;
}

}  // namespace

std::vector<MonitorInfo> EnumerateMonitors() {
    std::vector<MonitorInfo> monitors;
    EnumDisplayMonitors(nullptr, nullptr, MonitorProc, reinterpret_cast<LPARAM>(&monitors));

    const auto targets = QueryDisplayTargets();
    for (MonitorInfo& m : monitors) {
        if (auto it = targets.find(m.device); it != targets.end()) {
            m.id = it->second.devicePath;
            m.name = it->second.friendlyName;
        }
    }

    std::sort(monitors.begin(), monitors.end(), [](const MonitorInfo& a, const MonitorInfo& b) {
        if (a.primary != b.primary) return a.primary;
        if (a.bounds.left != b.bounds.left) return a.bounds.left < b.bounds.left;
        return a.bounds.top < b.bounds.top;
    });
    return monitors;
}

}  // namespace reopener
