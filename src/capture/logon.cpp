#include "capture/logon.h"

#include <windows.h>

#include <ntsecapi.h>

#include <format>

extern "C" NTSYSAPI NTSTATUS NTAPI RtlGetVersion(PRTL_OSVERSIONINFOW versionInfo);

namespace reopener {

namespace {

std::string FormatSystemTime(const SYSTEMTIME& t) {
    return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}Z", t.wYear, t.wMonth, t.wDay, t.wHour,
                       t.wMinute, t.wSecond);
}

}  // namespace

LogonIdentity CurrentLogonIdentity() {
    LogonIdentity identity;

    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return identity;

    TOKEN_STATISTICS stats{};
    DWORD size = 0;
    const BOOL ok = GetTokenInformation(token, TokenStatistics, &stats, sizeof(stats), &size);
    CloseHandle(token);
    if (!ok) return identity;

    LUID luid = stats.AuthenticationId;
    identity.id = std::format("{:x}:{:08x}", static_cast<unsigned long>(luid.HighPart),
                              static_cast<unsigned long>(luid.LowPart));

    PSECURITY_LOGON_SESSION_DATA data = nullptr;
    if (LsaGetLogonSessionData(&luid, &data) == 0 && data) {
        FILETIME ft;
        ft.dwLowDateTime = data->LogonTime.LowPart;
        ft.dwHighDateTime = static_cast<DWORD>(data->LogonTime.HighPart);
        SYSTEMTIME st;
        if (FileTimeToSystemTime(&ft, &st)) identity.time = FormatSystemTime(st);
    }
    if (data) LsaFreeReturnBuffer(data);
    return identity;
}

std::string NowIso8601Utc() {
    SYSTEMTIME now;
    GetSystemTime(&now);
    return FormatSystemTime(now);
}

int WindowsBuildNumber() {
    RTL_OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    if (RtlGetVersion(&info) < 0) return 0;
    return static_cast<int>(info.dwBuildNumber);
}

}  // namespace reopener
