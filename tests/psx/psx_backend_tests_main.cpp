#include "test_dispatch.h"

#include <array>
#include <cstddef>
#include <span>

namespace psx::test
{
int RunOtAbiTest();
int RunGpuConformanceTest();
} // namespace psx::test

int main(int argc, char** argv)
{
    constexpr std::array<bof3::test::SuiteEntry, 2> kSuites = {{
        {"ot_abi_test", &psx::test::RunOtAbiTest},
        {"gpu_conformance_test", &psx::test::RunGpuConformanceTest},
    }};
    return bof3::test::DispatchSuites(
        std::span<const char* const>(argv, static_cast<std::size_t>(argc)), kSuites);
}
