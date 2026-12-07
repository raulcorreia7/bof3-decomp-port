#pragma once

#include <cstdint>

namespace bof3::os {
bool MapFixed(std::uint32_t address, std::uint32_t size, const char* what);

bool SetExecutable(std::uint32_t address, std::uint32_t size, bool executable);

}
