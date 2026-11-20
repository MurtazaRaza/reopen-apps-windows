#pragma once

#include <filesystem>
#include <string>

#include "capture/logon.h"
#include "core/snapshot.h"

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

// Where the text of the last sign-in restore is kept.
std::filesystem::path LastRestorePath();

// The sign-in path: reopens the saved layout if it is marked and from an earlier sign-in, and
// clears the mark first so that it can never happen twice. Returns a process exit code.
// COM must be initialised on the calling thread.
int RunSignInRestore();

}  // namespace reopener
