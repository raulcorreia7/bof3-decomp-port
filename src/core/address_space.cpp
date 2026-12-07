#include "core/address_space.h"

#include <cstdint>
#include <cstring>

namespace bof3 {
namespace {
constexpr std::uint32_t kTcbTablePointer = 0x80000110U;
constexpr std::uint32_t kTcbTable = 0x8000E000U;

}

void SeedKernelRam() {
    std::memcpy(HostPointer(kTcbTablePointer), &kTcbTable, sizeof(kTcbTable));
}

}
