#include <windows.h>

#include <string>
#include <vector>

#include "shell/cli.h"

int wmain(int argc, wchar_t** argv) {
    // All output is UTF-8; window titles routinely contain non-ASCII text.
    SetConsoleOutputCP(CP_UTF8);

    std::vector<std::wstring> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    return reopener::RunCli(args);
}
