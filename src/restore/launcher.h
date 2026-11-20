#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "adapters/adapter.h"

namespace reopener {

// Joins a program and its arguments into one command line, quoted so that the standard
// Windows parsing (CommandLineToArgvW, the C runtime) gives back exactly these arguments.
std::wstring BuildCommandLine(const std::wstring& exe, const std::vector<std::wstring>& args);

// A short description of a step for people: the command line, or the app ID.
std::string DescribeStep(const LaunchStep& step);

struct LaunchResult {
    bool ok = false;
    std::uint32_t pid = 0;  // 0 when Windows did not say which process it started
    std::string error;
};

// Starts one step. The new process gets the user's standard environment, not a copy of
// ours, so an app comes back the same way whether Reopener was started at sign-in or from a
// terminal with its own variables. COM must be initialised on the calling thread.
LaunchResult Launch(const LaunchStep& step);

}  // namespace reopener
