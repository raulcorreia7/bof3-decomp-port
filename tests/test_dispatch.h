#pragma once

#include <cstdio>
#include <span>
#include <string_view>

namespace bof3::test
{
struct SuiteEntry
{
    std::string_view name;
    int (*run)();
};

inline int DispatchSuites(std::span<const char* const> args, std::span<const SuiteEntry> suites)
{
    if (args.size() < 2U)
    {
        for (const SuiteEntry& suite : suites)
        {
            if (const int rc = suite.run(); rc != 0)
            {
                return rc;
            }
        }
        return 0;
    }
    const std::string_view target = args[1];
    for (const SuiteEntry& suite : suites)
    {
        if (suite.name == target)
        {
            return suite.run();
        }
    }
    std::fprintf(stderr, "unknown test suite: %.*s\n", static_cast<int>(target.size()),
                 target.data());
    return 1;
}
} // namespace bof3::test
