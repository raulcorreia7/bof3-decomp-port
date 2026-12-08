#include "psx/call_hooks.h"

#include "psx/address_space.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace psx
{
namespace
{
constexpr std::uint32_t kWordAlignMask = 3U;
constexpr unsigned kWordShift = 2U;

std::array<const void*, kFnSlots>& FnTable()
{
    static std::array<const void*, kFnSlots> s_table{};
    return s_table;
}

std::optional<std::size_t> FnSlot(std::uint32_t address)
{
    if (!InRam(address) || (address & kWordAlignMask) != 0U)
    {
        return std::nullopt;
    }
    return static_cast<std::size_t>((address - kRamBase) >> kWordShift);
}

} // namespace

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

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    const void* bof3_resolve_fn(std::uint32_t address)
    {
        return psx::ResolveNativeFunction(address);
    }
}
// NOLINTEND(readability-identifier-naming)
