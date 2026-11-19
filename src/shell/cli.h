#pragma once

#include <string>
#include <vector>

namespace reopener {

// Runs one command-line verb. args excludes argv[0]. Returns the process exit code:
// 0 success, 1 failure, 2 usage error.
int RunCli(const std::vector<std::wstring>& args);

}  // namespace reopener
