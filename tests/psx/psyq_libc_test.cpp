#include "psx/psyq_libc.h"

#include <array>
#include <climits>
#include <cstdio>
#include <cstring>
#include <string>

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

namespace psx::test
{
namespace
{
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

void CheckAbs()
{
    CHECK(PsxLibc_Abs(0) == 0);
    CHECK(PsxLibc_Abs(5) == 5);
    CHECK(PsxLibc_Abs(-5) == 5);
    CHECK(PsxLibc_Abs(INT_MAX) == INT_MAX);
    CHECK(PsxLibc_Abs(INT_MIN) == INT_MIN);
}

void CheckMemory()
{
    std::array<char, 8> dst{};
    CHECK(PsxLibc_Memcpy(dst.data(), "abc", 3) == dst.data());
    CHECK(std::memcmp(dst.data(), "abc", 3) == 0);
    CHECK(PsxLibc_Memcpy(dst.data(), nullptr, 0) == dst.data());
    CHECK(PsxLibc_Memcpy(nullptr, "abc", 3) == nullptr);
    std::array<char, 6> overlap{'a', 'b', 'c', 'd', 'e', 'f'};
    CHECK(PsxLibc_Memcpy(overlap.data() + 1, overlap.data(), 4) == overlap.data() + 1);
    CHECK(std::memcmp(overlap.data(), "aabcd", 5) == 0);
    CHECK(PsxLibc_Memmove(overlap.data(), overlap.data() + 1, 3) == overlap.data());
    CHECK(PsxLibc_Memset(dst.data(), 'x', 3) == dst.data());
    CHECK(std::memcmp(dst.data(), "xxx", 3) == 0);
    CHECK(PsxLibc_Memset(nullptr, 'x', 3) == nullptr);
    CHECK(PsxLibc_Memset(dst.data(), 'y', 0) == dst.data());
}

void CheckStrings()
{
    CHECK(PsxLibc_StrLen("abcd") == 4);
    CHECK(PsxLibc_StrLen(nullptr) == 0);
    std::array<char, 8> buf{};
    buf.fill('z');
    CHECK(PsxLibc_StrCpy(buf.data(), "hi") == buf.data());
    CHECK(std::strcmp(buf.data(), "hi") == 0);
    buf.fill('z');
    CHECK(PsxLibc_StrNCpy(buf.data(), "hi", 5) == buf.data());
    CHECK(buf[0] == 'h' && buf[1] == 'i' && buf[2] == '\0' && buf[3] == '\0' && buf[4] == '\0');
    CHECK(PsxLibc_StrCat(buf.data(), "!") == buf.data());
    CHECK(std::strcmp(buf.data(), "hi!") == 0);
    CHECK(PsxLibc_StrCmp("a", "a") == 0);
    CHECK(PsxLibc_StrCmp("a", "b") < 0);
    CHECK(PsxLibc_StrCmp(nullptr, "") == 0);
    CHECK(PsxLibc_StrCmp("", nullptr) == 0);
    CHECK(PsxLibc_StrCmp("a", nullptr) > 0);
    CHECK(PsxLibc_StrNCmp("abc", "abd", 2) == 0);
    CHECK(PsxLibc_StrNCmp("abc", "abd", 3) < 0);
    CHECK(PsxLibc_StrNCmp(nullptr, "abc", 0) == 0);
}

void CheckSprintf()
{
    std::array<char, 256> out{};
    CHECK(PsxLibc_Sprintf(out.data(), "%3d", 7) == 3);
    CHECK(std::strcmp(out.data(), "  7") == 0);
    CHECK(PsxLibc_Sprintf(out.data(), "%02d", 5) == 2);
    CHECK(std::strcmp(out.data(), "05") == 0);
    CHECK(PsxLibc_Sprintf(out.data(), "%d", -42) == 3);
    CHECK(std::strcmp(out.data(), "-42") == 0);
    CHECK(PsxLibc_Sprintf(out.data(), "%05d", -42) == 5);
    CHECK(std::strcmp(out.data(), "-0042") == 0);
    CHECK(PsxLibc_Sprintf(out.data(), "%d", INT_MIN) == 11);
    CHECK(std::strcmp(out.data(), "-2147483648") == 0);
    CHECK(PsxLibc_Sprintf(out.data(), "%02X", 0xAB) == 2);
    CHECK(std::strcmp(out.data(), "AB") == 0);
    CHECK(PsxLibc_Sprintf(out.data(), "%u", 4000000000U) == 10);
    CHECK(std::strcmp(out.data(), "4000000000") == 0);
    CHECK(PsxLibc_Sprintf(out.data(), "%-5d|", 7) == 6);
    CHECK(std::strcmp(out.data(), "7    |") == 0);
    CHECK(PsxLibc_Sprintf(out.data(), "%s-%c-%%", "hi", 'x') == 6);
    CHECK(std::strcmp(out.data(), "hi-x-%") == 0);
    std::array<char, 64> expected{};
    std::snprintf(expected.data(), expected.size(), "%f", 1.5);
    CHECK(PsxLibc_Sprintf(out.data(), "%f", 1.5) == static_cast<int>(std::strlen(expected.data())));
    CHECK(std::strcmp(out.data(), expected.data()) == 0);
    const std::string long_text(300, 'a');
    CHECK(PsxLibc_Sprintf(out.data(), "%s", long_text.c_str()) == 128);
    CHECK(std::strlen(out.data()) == 128);
    CHECK(PsxLibc_Sprintf(nullptr, "%d", 1) == -1);
    CHECK(PsxLibc_Sprintf(out.data(), nullptr) == -1);
    CHECK(out[0] == '\0');
}
} // namespace

int RunPsyqLibcTest()
{
    CheckAbs();
    CheckMemory();
    CheckStrings();
    CheckSprintf();
    if (g_failures != 0)
    {
        return 1;
    }
    std::printf("psyq_libc tests: all passed\n");
    return 0;
}

} // namespace psx::test
