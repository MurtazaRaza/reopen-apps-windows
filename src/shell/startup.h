#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

#include "capture/logon.h"
#include "core/snapshot.h"
#include "restore/orchestrator.h"

namespace reopener {

// ---- What a sign-in should do with the saved snapshot ------------------------------------------

enum class SignInDecision {
    Restore,      // marked for reopening, and saved in an earlier sign-in
    NotPending,   // nobody asked for it to be reopened
    SameSession,  // marked, but saved in this very sign-in: the shutdown never happened
};

// A snapshot is reopened once, at the first sign-in after the one that saved it. The sign-in
// is identified by its ID and its time together, because IDs repeat across reboots.
SignInDecision DecideSignIn(const Snapshot& snapshot, const LogonIdentity& now);

// ---- Starting at sign-in --------------------------------------------------------------------------

// The windowless program that runs at sign-in, next to this executable.
std::filesystem::path BackgroundExePath();

// The command line Windows runs at sign-in.
std::wstring SignInCommand(const std::filesystem::path& backgroundExe);

// The standing entry (the Run key): Reopener starts at every sign-in.
bool IsAutostartOn();
bool SetAutostart(bool on, std::string* error);

// The one-time entry (the RunOnce key): Windows runs it at the next sign-in and removes it.
// Used when autostart is off, so that "restart and reopen" needs no standing entry.
bool IsArmedOnce();
bool ArmOnce(std::string* error);
void DisarmOnce();

// ---- Windows settings that overlap with Reopener ---------------------------------------------

// "Automatically save my restartable apps and restart them when I sign back in".
bool WindowsRestartsApps();
// File Explorer's "Restore previous folder windows at logon".
bool ExplorerReopensFolders();

// ---- The pending mark -------------------------------------------------------------------------------

// Sets or clears the mark on the saved snapshot, keeping the layout. False when there is no
// snapshot or it cannot be written.
bool SetPending(const std::filesystem::path& snapshotPath, bool pending, std::string* error);

// ---- Restart, shut down, sign out -------------------------------------------------------------

// Captures the layout, saves it marked for reopening, and makes sure something runs at the
// next sign-in (the one-time entry, unless autostart is on). Null, with `error` set, when any
// of that fails; then nothing is left marked.
std::optional<Snapshot> SaveForExit(std::string* error);

// After an exit that did not happen: clears the mark and the one-time sign-in entry.
void DisarmExit();

// ---- Restoring at sign-in ---------------------------------------------------------------------

// Where the text of the last restore that had no console (at sign-in, or from the tray) is kept.
std::filesystem::path LastRestorePath();
void WriteLastRestore(const std::string& text);

struct SignInHooks {
    const std::atomic<bool>* cancel = nullptr;  // stops the waiting and the restore
    std::function<void(const std::string&)> progress;
    std::function<void(int done, int total)> counts;
    std::function<void()> starting;  // the wait is over and apps are about to be started
};

struct SignInResult {
    int code = 0;           // a process exit code
    bool restored = false;  // a restore ran (it may have been cancelled)
    std::optional<Snapshot> saved;
    RestoreReport report;
};

// The sign-in path: reopens the saved layout if it is marked and from an earlier sign-in, and
// clears the mark first so that it can never happen twice. Writes the outcome to
// LastRestorePath(). COM must be initialised on the calling thread.
SignInResult RunSignInRestore(const SignInHooks& hooks = {});

}  // namespace reopener
