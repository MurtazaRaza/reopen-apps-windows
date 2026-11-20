#include <doctest/doctest.h>

#include "core/cmdline.h"
#include "restore/launcher.h"

using namespace reopener;

TEST_CASE("BuildCommandLine quotes only where needed") {
    CHECK(BuildCommandLine(L"C:\\App\\a.exe", {}) == L"\"C:\\App\\a.exe\"");
    CHECK(BuildCommandLine(L"C:\\App\\a.exe", {L"--flag", L"C:\\x\\y.txt"}) ==
          L"\"C:\\App\\a.exe\" --flag C:\\x\\y.txt");
    CHECK(BuildCommandLine(L"a.exe", {L"two words"}) == L"\"a.exe\" \"two words\"");
    CHECK(BuildCommandLine(L"a.exe", {L""}) == L"\"a.exe\" \"\"");
}

TEST_CASE("BuildCommandLine survives the round trip through Windows' own parser") {
    const std::vector<std::vector<std::wstring>> cases = {
        {},
        {L"plain"},
        {L"two words", L"three more words"},
        {L""},
        {L"C:\\Program Files\\App\\"},          // trailing backslash inside quotes
        {L"C:\\no-space\\"},                    // trailing backslash, no quotes needed
        {L"say \"hi\""},                        // embedded quotes
        {L"back\\\"slash quote"},               // backslash before a quote
        {L"ends with two\\\\", L"next"},        // doubled trailing backslashes
        {L"-projectPath", L"E:\\Projs\\My Game"},
        {L"tab\there"},
        {L"--name=va lue", L"/select,C:\\a b\\c"},
    };
    const std::wstring exe = L"C:\\Program Files\\Some App\\app.exe";
    for (const std::vector<std::wstring>& args : cases) {
        const std::vector<std::wstring> parsed = SplitCommandLine(BuildCommandLine(exe, args));
        REQUIRE(parsed.size() == args.size() + 1);
        CHECK(parsed[0] == exe);
        for (size_t i = 0; i < args.size(); ++i) CHECK(parsed[i + 1] == args[i]);
    }
}

TEST_CASE("DescribeStep shows what would be started") {
    LaunchStep process;
    process.exe = "C:\\Tools\\Edit.exe";
    process.args = {"--open", "my file.txt"};
    CHECK(DescribeStep(process) == "\"C:\\Tools\\Edit.exe\" --open \"my file.txt\"");

    LaunchStep packaged;
    packaged.kind = LaunchStep::Kind::PackagedApp;
    packaged.aumid = "Claude_abc!Claude";
    CHECK(DescribeStep(packaged) == "app Claude_abc!Claude");
}
