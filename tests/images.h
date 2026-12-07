// Synthetic program images for the registry tests: calls through PS1 addresses, run in a
// child process when they may end it.
#pragma once

#include <cstdint>

namespace bof3::test {

inline constexpr std::uint32_t kWindow = 0x80100000U;  // one load window two images share
inline constexpr std::uint32_t kFunctionSize = 16;
inline constexpr int kUnservedExitStatus = 3;

// The `native` field of a function whose unit did not build.
const void* NoBody(std::uint32_t address);

int CallAt(std::uint32_t address);

// The exit status of a child process that calls `address`, its stderr silenced.
int ExitStatusOfCall(std::uint32_t address);

}  // namespace bof3::test
