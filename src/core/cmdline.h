#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace reopener {

// Splits a full Windows command line into arguments, argv[0] included, using the same rules the
// shell uses.
std::vector<std::wstring> SplitCommandLine(const std::wstring& commandLine);

// True for a switch (-x, --x, /x) whose name suggests it carries a credential: tokens,
// passwords, secrets, API keys, session IDs. `extra` adds more words (lower case) to look for.
bool IsSecretSwitch(std::string_view arg, const std::vector<std::string>& extra = {});

struct SanitizedArgs {
    std::vector<std::string> kept;
    int dropped = 0;  // number of arguments removed, values included
};

// Removes secret switches and their values so they are never written to disk or replayed.
// Handles both "--token=abc" and "--token abc". Expects arguments without argv[0].
SanitizedArgs SanitizeArgs(const std::vector<std::string>& args,
                           const std::vector<std::string>& extra = {});

}  // namespace reopener
