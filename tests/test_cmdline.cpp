#include <doctest/doctest.h>

#include "core/cmdline.h"
#include "core/strutil.h"

using namespace reopener;

TEST_CASE("SplitCommandLine follows shell quoting rules") {
    const auto argv =
        SplitCommandLine(L"\"C:\\Program Files\\App\\app.exe\" --flag \"two words\" plain");
    REQUIRE(argv.size() == 4);
    CHECK(argv[0] == L"C:\\Program Files\\App\\app.exe");
    CHECK(argv[1] == L"--flag");
    CHECK(argv[2] == L"two words");
    CHECK(argv[3] == L"plain");

    CHECK(SplitCommandLine(L"").empty());
}

TEST_CASE("IsSecretSwitch recognises credential-bearing switches only") {
    CHECK(IsSecretSwitch("--token=abc"));
    CHECK(IsSecretSwitch("-accessToken"));
    CHECK(IsSecretSwitch("/Password"));
    CHECK(IsSecretSwitch("--api-key"));
    CHECK(IsSecretSwitch("-hubSessionId"));
    CHECK(IsSecretSwitch("--client-secret=x"));

    CHECK_FALSE(IsSecretSwitch("--restore-last-session"));
    CHECK_FALSE(IsSecretSwitch("-projectPath"));
    CHECK_FALSE(IsSecretSwitch("--profile-directory=Default"));
    CHECK_FALSE(IsSecretSwitch("token"));          // positional, not a switch
    CHECK_FALSE(IsSecretSwitch("C:\\tokens\\a"));  // a path that happens to contain the word
    CHECK_FALSE(IsSecretSwitch("-"));
}

TEST_CASE("SanitizeArgs drops secret switches and their values") {
    SUBCASE("inline value") {
        const auto r = SanitizeArgs({"--user=me", "--token=abc123", "file.txt"});
        CHECK(r.kept == std::vector<std::string>{"--user=me", "file.txt"});
        CHECK(r.dropped == 1);
    }
    SUBCASE("separate value") {
        const auto r = SanitizeArgs({"-projectPath", "E:\\proj", "-accessToken", "abc123", "-x"});
        CHECK(r.kept == std::vector<std::string>{"-projectPath", "E:\\proj", "-x"});
        CHECK(r.dropped == 2);
    }
    SUBCASE("secret switch followed by another switch keeps the next switch") {
        const auto r = SanitizeArgs({"--password", "--verbose"});
        CHECK(r.kept == std::vector<std::string>{"--verbose"});
        CHECK(r.dropped == 1);
    }
    SUBCASE("secret switch at the end") {
        const auto r = SanitizeArgs({"a", "--token"});
        CHECK(r.kept == std::vector<std::string>{"a"});
        CHECK(r.dropped == 1);
    }
    SUBCASE("nothing to drop") {
        const auto r = SanitizeArgs({"--restore-last-session", "C:\\a b\\c.txt"});
        CHECK(r.kept.size() == 2);
        CHECK(r.dropped == 0);
    }
}

TEST_CASE("UTF-8 conversion round trips") {
    const std::wstring wide = L"Notes \u2014 r\u00e9sum\u00e9 \U0001F600";
    CHECK(ToWide(ToUtf8(wide)) == wide);
    CHECK(ToUtf8(L"").empty());
}

TEST_CASE("Truncate never splits a surrogate pair") {
    CHECK(Truncate(L"short", 10) == L"short");
    CHECK(Truncate(L"abcdefghij", 5) == L"abcd\u2026");

    // Cutting to 3 would keep 'a' plus only the first half of the emoji; it must drop both halves.
    const std::wstring withEmoji = L"a\U0001F600bcdef";
    CHECK(Truncate(withEmoji, 3) == L"a\u2026");
}
