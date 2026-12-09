#include "test_dispatch.h"

#include <array>
#include <cstddef>
#include <span>

extern "C" int RunCompatHeadersCTest(void);
int RunCompatHeadersCxxTest();

int main(int argc, char** argv)
{
    constexpr std::array<bof3::test::SuiteEntry, 2> kSuites = {{
        {"psyq_compat_c_test", &RunCompatHeadersCTest},
        {"psyq_compat_cpp_test", &RunCompatHeadersCxxTest},
    }};
    return bof3::test::DispatchSuites(
        std::span<const char* const>(argv, static_cast<std::size_t>(argc)), kSuites);
}
