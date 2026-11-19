#pragma once

#include <string>

namespace reopener {

struct LogonIdentity {
    std::string id;    // logon session LUID, "high:low" in hex
    std::string time;  // logon time, ISO 8601 UTC; empty if unavailable
};

// Identifies the current sign-in. A restore only fires when this differs from the snapshot's.
LogonIdentity CurrentLogonIdentity();

std::string NowIso8601Utc();
int WindowsBuildNumber();

}  // namespace reopener
