#include "core/call_hooks.h"

#include "core/address_space.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace bof3 {
namespace {
#if UINTPTR_MAX == 0xFFFFFFFFu
constexpr std::uint8_t kJmpRel32 = 0xE9;

using Thunk = std::array<std::uint8_t, kThunkSize>;

Thunk MakeThunk(std::uint32_t address, const void* native) {
    const auto target = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(native));
    const std::uint32_t displacement = target - (address + kThunkSize);

    Thunk thunk{kJmpRel32};
    std::memcpy(&thunk[1], &displacement, sizeof(displacement));
    return thunk;
}

bool HasThunk(const void* native, std::uint32_t size) {
    return native != nullptr && size >= kThunkSize;
}
#endif

std::array<const void*, kFnSlots>& FnTable() {
    static std::array<const void*, kFnSlots> table{};
    return table;
}

std::array<std::uint8_t, kRamSize>& RetailShadow() {
    static std::array<std::uint8_t, kRamSize> shadow{};
    return shadow;
}

}

void BindNativeFunction(std::uint32_t address, const void* native) {
    if (!InRam(address) || (address & 3U) != 0U) {
        return;
    }
    FnTable()[(address - kRamBase) >> 2U] = native;
}

void ClearNativeRange(std::uint32_t begin, std::uint32_t end) {
    const std::uint32_t lo = std::max(begin, kRamBase);
    const std::uint32_t hi = std::min(end, kRamBase + kRamSize);
    if (hi <= lo) {
        return;
    }
    const std::size_t first = (lo - kRamBase) >> 2U;
    const std::size_t last = (hi - kRamBase + 3U) >> 2U;
    std::fill(FnTable().begin() + static_cast<std::ptrdiff_t>(first),
              FnTable().begin() + static_cast<std::ptrdiff_t>(std::min(last, kFnSlots)), nullptr);
}

const void* ResolveNativeFunction(std::uint32_t address) {
    if (!InRam(address) || (address & 3U) != 0U) {
        return nullptr;
    }
    return FnTable()[(address - kRamBase) >> 2U];
}

void WriteHook(std::uint32_t address, std::uint32_t size, const void* native) {
    BindNativeFunction(address, native);
#if UINTPTR_MAX == 0xFFFFFFFFu
    std::uint8_t* code = HostPointer(address);
    std::memset(code, kTrapOpcode, size);
    if (HasThunk(native, size)) {
        std::memcpy(code, MakeThunk(address, native).data(), kThunkSize);
    }
#else
    (void)size;
#endif
}

void SaveRetailCode(std::uint32_t address, const std::uint8_t* bytes, std::uint32_t size) {
    std::memcpy(RetailShadow().data() + (address - kRamBase), bytes, size);
}

void CopyRetailCode(std::uint32_t address, std::uint32_t size, std::uint8_t* out) {
    std::memcpy(out, RetailShadow().data() + (address - kRamBase), size);
}

}

extern "C" {
const void* bof3_resolve_fn(std::uint32_t address) {
    return bof3::ResolveNativeFunction(address);
}
}
