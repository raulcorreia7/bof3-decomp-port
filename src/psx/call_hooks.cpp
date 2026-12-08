#include "psx/call_hooks.h"

#include "base/platform.h"
#include "psx/address_space.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

namespace bof3
{
namespace
{
constexpr std::uint32_t kWordAlignMask = 3U;
constexpr unsigned kWordShift = 2U;

#if BOF3_PTR32
constexpr std::uint8_t kJmpRel32 = 0xE9;

using Thunk = std::array<std::uint8_t, kThunkSize>;

Thunk MakeThunk(std::uint32_t address, const void* native)
{
    const auto target = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(native));
    const std::uint32_t displacement = target - (address + kThunkSize);

    Thunk thunk{kJmpRel32};
    std::memcpy(&thunk[1], &displacement, sizeof(displacement));
    return thunk;
}

bool HasThunk(const void* native, std::uint32_t size)
{
    return native != nullptr && size >= kThunkSize;
}
#endif

std::array<const void*, kFnSlots>& FnTable()
{
    static std::array<const void*, kFnSlots> s_table{};
    return s_table;
}

std::array<std::uint8_t, kRamSize>& RetailShadow()
{
    static std::array<std::uint8_t, kRamSize> s_shadow{};
    return s_shadow;
}

std::optional<std::size_t> FnSlot(std::uint32_t address)
{
    if (!InRam(address) || (address & kWordAlignMask) != 0U)
    {
        return std::nullopt;
    }
    return static_cast<std::size_t>((address - kRamBase) >> kWordShift);
}

}

void BindNativeFunction(std::uint32_t address, const void* native)
{
    if (const auto slot = FnSlot(address))
    {
        FnTable()[*slot] = native;
    }
}

void ClearNativeRange(std::uint32_t begin, std::uint32_t end)
{
    const std::uint32_t lo = std::max(begin, kRamBase);
    const std::uint32_t hi = std::min(end, kRamBase + kRamSize);
    if (hi <= lo)
    {
        return;
    }
    const std::size_t first = (lo - kRamBase) >> kWordShift;
    const std::size_t last = (hi - kRamBase + kWordAlignMask) >> kWordShift;
    std::fill(FnTable().begin() + static_cast<std::ptrdiff_t>(first),
              FnTable().begin() + static_cast<std::ptrdiff_t>(std::min(last, kFnSlots)), nullptr);
}

const void* ResolveNativeFunction(std::uint32_t address)
{
    const auto slot = FnSlot(address);
    return slot ? FnTable()[*slot] : nullptr;
}

void WriteHook(std::uint32_t address, std::uint32_t size, const void* native)
{
    BindNativeFunction(address, native);
#if BOF3_PTR32
    std::uint8_t* code = HostPointer(address);
    std::memset(code, kTrapOpcode, size);
    if (HasThunk(native, size))
    {
        std::memcpy(code, MakeThunk(address, native).data(), kThunkSize);
    }
#else
    (void)size;
#endif
}

void SaveRetailCode(std::uint32_t address, const std::uint8_t* bytes, std::uint32_t size)
{
    std::memcpy(RetailShadow().data() + (address - kRamBase), bytes, size);
}

void CopyRetailCode(std::uint32_t address, std::uint32_t size, std::uint8_t* out)
{
    std::memcpy(out, RetailShadow().data() + (address - kRamBase), size);
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    const void* bof3_resolve_fn(std::uint32_t address)
    {
        return bof3::ResolveNativeFunction(address);
    }
}
// NOLINTEND(readability-identifier-naming)
