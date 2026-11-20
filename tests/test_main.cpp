#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <windows.h>

#include <filesystem>
#include <string>

// The tests read settings through the code under test, which looks in the data folder. They
// get an empty one of their own, so that your config.json never changes their outcome.
int main(int argc, char** argv) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / ("ReopenerUnit-" + std::to_string(GetCurrentProcessId()));
    SetEnvironmentVariableW(L"REOPENER_DATA_DIR", dir.c_str());

    doctest::Context context(argc, argv);
    const int code = context.run();

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    return code;
}
