#include <doctest/doctest.h>

#include "shell/power.h"
#include "shell/startup.h"

using namespace reopener;

namespace {

Snapshot Marked(std::string id, std::string time) {
    Snapshot s;
    s.pending = true;
    s.logonSession = LogonSession{std::move(id), std::move(time)};
    return s;
}

}  // namespace

TEST_CASE("a layout that is not marked is never reopened at sign-in") {
    Snapshot s = Marked("0:3e7a1", "2026-11-19T08:00:00Z");
    s.pending = false;
    CHECK(DecideSignIn(s, {"0:99999", "2026-11-20T08:00:00Z"}) == SignInDecision::NotPending);
}

TEST_CASE("a marked layout is reopened at the next sign-in") {
    const Snapshot s = Marked("0:3e7a1", "2026-11-19T08:00:00Z");
    CHECK(DecideSignIn(s, {"0:5b2c0", "2026-11-20T09:30:00Z"}) == SignInDecision::Restore);
}

TEST_CASE("a marked layout saved in this sign-in is left alone") {
    // The shutdown was cancelled, or has not happened yet.
    const Snapshot s = Marked("0:3e7a1", "2026-11-19T08:00:00Z");
    CHECK(DecideSignIn(s, {"0:3e7a1", "2026-11-19T08:00:00Z"}) == SignInDecision::SameSession);
}

TEST_CASE("the same session ID after a reboot is still another sign-in") {
    // Session IDs count up from each boot, so they repeat. The sign-in time does not.
    const Snapshot s = Marked("0:3e7a1", "2026-11-19T08:00:00Z");
    CHECK(DecideSignIn(s, {"0:3e7a1", "2026-11-20T09:30:00Z"}) == SignInDecision::Restore);
}

TEST_CASE("without a way to tell sign-ins apart nothing is reopened") {
    CHECK(DecideSignIn(Marked("", ""), {"0:5b2c0", "t"}) == SignInDecision::SameSession);
    CHECK(DecideSignIn(Marked("0:3e7a1", "t"), {"", ""}) == SignInDecision::SameSession);
    // The time is missing on one side: the ID alone decides.
    CHECK(DecideSignIn(Marked("0:3e7a1", ""), {"0:3e7a1", "t"}) == SignInDecision::SameSession);
    CHECK(DecideSignIn(Marked("0:3e7a1", ""), {"0:5b2c0", "t"}) == SignInDecision::Restore);
}

TEST_CASE("the sign-in command quotes the program and asks for the sign-in path") {
    CHECK(SignInCommand("C:\\Program Files\\Reopener\\reopenerw.exe") ==
          L"\"C:\\Program Files\\Reopener\\reopenerw.exe\" --autostart");
}

TEST_CASE("Windows is never asked to force apps closed") {
    for (const PowerAction action : {PowerAction::Restart, PowerAction::Shutdown, PowerAction::SignOut}) {
        CHECK((ExitFlags(action) & (EWX_FORCE | EWX_FORCEIFHUNG)) == 0u);
        // Nor to restart apps itself: that is Reopener's job here.
        CHECK((ExitFlags(action) & EWX_RESTARTAPPS) == 0u);
    }
    CHECK(ExitFlags(PowerAction::Restart) == static_cast<UINT>(EWX_REBOOT));
    CHECK(ExitFlags(PowerAction::SignOut) == static_cast<UINT>(EWX_LOGOFF));
    // "Shut down" keeps Fast Startup working, as it does from the Start menu.
    CHECK((ExitFlags(PowerAction::Shutdown) & EWX_HYBRID_SHUTDOWN) != 0u);
    CHECK((ExitFlags(PowerAction::Shutdown) & EWX_SHUTDOWN) != 0u);
}
