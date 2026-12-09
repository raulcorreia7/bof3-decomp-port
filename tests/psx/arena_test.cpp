#include "psx/arena.h"
#include "psx/console.h"

#include "platform/platform.h"
#if !CORE_PTR32
#include "psx/address_space.h"
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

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

void TestSixteenArenas()
{
    MemoryArenas arenas;

    // Verify all 16 regions are non-overlapping, sorted, 16-byte aligned, writable, and zeroed.
    std::uint32_t expected_base = kArenaRangeBase;
    for (std::size_t i = 0; i < kArenaCount; ++i)
    {
        const ArenaDesc& desc = kArenaTable[i];
        CHECK(static_cast<std::size_t>(desc.id) == i);
        CHECK(desc.ps1_base == expected_base);
        CHECK(desc.size > 0U && (desc.ps1_base % kArenaAlign) == 0U);
        CHECK((desc.size % kArenaAlign) == 0U);

        const std::span<std::uint8_t> region = arenas.Region(desc.id);
        CHECK(region.size() == desc.size);
        CHECK((reinterpret_cast<std::uintptr_t>(region.data()) % kArenaAlign) == 0U);
        CHECK(std::ranges::all_of(region, [](std::uint8_t b) { return b == 0U; }));

        CHECK(arenas.Resolve(desc.ps1_base) == region.data());
        CHECK(arenas.Resolve(desc.ps1_base + desc.size - 1U) == region.data() + desc.size - 1U);
        CHECK(arenas.GuestAddress(region.data()) == desc.ps1_base);
        CHECK(arenas.GuestAddress(region.data() + desc.size - 1U) ==
              desc.ps1_base + desc.size - 1U);

        const auto marker = static_cast<std::uint8_t>(0xA0U + i);
        region.front() = marker;
        region.back() = static_cast<std::uint8_t>(~marker);
        expected_base += desc.size;
    }
    CHECK(expected_base == kArenaRangeEnd);

    for (std::size_t i = 0; i < kArenaCount; ++i)
    {
        const auto marker = static_cast<std::uint8_t>(0xA0U + i);
        const std::span<const std::uint8_t> region = arenas.Region(static_cast<ArenaId>(i));
        CHECK(region.front() == marker && region.back() == static_cast<std::uint8_t>(~marker));
    }
}

void TestScratchpadAndSnapshot()
{
    MemoryArenas arenas;
    arenas.Region(ArenaId::Text).front() = 0xA0U;
    arenas.Region(ArenaId::SndHeap).back() = 0x50U;

    const std::span<std::uint8_t> sp = arenas.Scratchpad();
    CHECK(sp.size() == kArenaScratchpadBytes);
    CHECK((reinterpret_cast<std::uintptr_t>(sp.data()) % kArenaAlign) == 0U);
    CHECK(arenas.Resolve(kArenaScratchpadBase) == sp.data());
    CHECK(arenas.Resolve(kArenaScratchpadBase + kArenaScratchpadBytes - 1U) ==
          sp.data() + kArenaScratchpadBytes - 1U);
    CHECK(arenas.GuestAddress(sp.data()) == kArenaScratchpadBase);
    CHECK(arenas.Resolve(kArenaScratchpadBase + kArenaScratchpadBytes) ==
          sp.data() + kArenaScratchpadBytes);
    CHECK(arenas.Resolve(kArenaScratchpadBase + kArenaScratchpadBytes + 1U) == nullptr);
    sp[0x44U] = 0x5AU;

    std::vector<std::uint8_t> snap;
    CHECK(arenas.CaptureSnapshot(snap));
    CHECK(snap.size() == MemoryArenas::SnapshotSize());

    arenas.Reset();
    CHECK(arenas.Region(ArenaId::Text).front() == 0U);
    CHECK(arenas.Region(ArenaId::SndHeap).back() == 0U);
    CHECK(arenas.Scratchpad()[0x44U] == 0U);

    CHECK(arenas.RestoreSnapshot(snap));
    CHECK(arenas.Region(ArenaId::Text).front() == 0xA0U);
    CHECK(arenas.Region(ArenaId::SndHeap).back() == 0x50U);
    CHECK(arenas.Scratchpad()[0x44U] == 0x5AU);
    CHECK(!arenas.RestoreSnapshot(std::span<const std::uint8_t>(snap.data(), 16U)));
}

void CheckExternalScratchpadShifts(MemoryArenas& def, std::uint8_t* sp_base, std::size_t delta1,
                                   std::size_t delta2)
{
    CHECK(def.Resolve(kArenaScratchpadBase + 0x10U) == sp_base + 0x10U);
    CHECK(def.Resolve(kArenaScratchpadBase + 0x14U) == sp_base + 0x14U + delta1);
    CHECK(def.Resolve(kArenaScratchpadBase + 0x34U) == sp_base + 0x34U + delta1);
    CHECK(def.Resolve(kArenaScratchpadBase + 0x44U) == sp_base + 0x44U + delta1);
    CHECK(def.Resolve(kArenaScratchpadBase + 0x48U) == sp_base + 0x48U + delta2);
    CHECK(def.GuestAddress(sp_base + 0x10U) == kArenaScratchpadBase + 0x10U);
    CHECK(def.GuestAddress(sp_base + 0x14U + delta1) == kArenaScratchpadBase + 0x14U);
    CHECK(def.GuestAddress(sp_base + 0x44U + delta1) == kArenaScratchpadBase + 0x44U);
    CHECK(def.GuestAddress(sp_base + 0x48U + delta2) == kArenaScratchpadBase + 0x48U);
    CHECK(def.Resolve(kArenaScratchpadBase + kArenaScratchpadBytes) ==
          sp_base + kArenaScratchpadBytes);
    CHECK(def.ExternalScratchpad().data() == sp_base);
    CHECK(def.ExternalScratchpad().size() == kArenaScratchpadBytes + kArenaAlign);
}

void TestExternalScratchpadBinding()
{
    alignas(16) std::array<std::uint8_t, kArenaTotalBytes> ext_slab{};
    alignas(16) std::array<std::uint8_t, kArenaScratchpadBytes + kArenaAlign> ext_sp{};
    BindDefaultArenas(ext_slab.data(), ext_sp.data());
    MemoryArenas* prev_active = SetActiveArenas(nullptr);
    MemoryArenas& def = *ActiveArenas();
#if CORE_PTR32
    constexpr std::size_t kDelta1 = 0U;
    constexpr std::size_t kDelta2 = 0U;
#else
    constexpr std::size_t kDelta1 = 4U;
    constexpr std::size_t kDelta2 = 8U;
#endif
    CheckExternalScratchpadShifts(def, ext_sp.data(), kDelta1, kDelta2);

    std::array<std::uint8_t, 128> res_a{};
    std::array<std::uint8_t, 128> res_b{};
    ClearResidentRegions();
    RegisterResidentRegion(res_a.data(), res_a.size());
    const auto area_ptr_a = reinterpret_cast<std::uintptr_t>(def.Resolve(0x80104100U));
    const auto self_ptr_a = reinterpret_cast<std::uintptr_t>(res_a.data() + 0x20U);
    std::memcpy(ext_sp.data() + 0x10U, &area_ptr_a, sizeof(area_ptr_a));
    std::memcpy(ext_sp.data() + 0x44U + kDelta1, &self_ptr_a, sizeof(self_ptr_a));
    ext_sp[0x3FFU + kDelta2] = 0xE7U;

    std::vector<std::uint8_t> snap;
    CHECK(def.CaptureSnapshot(snap));

    alignas(16) std::array<std::uint8_t, kArenaTotalBytes> ext_slab_b{};
    alignas(16) std::array<std::uint8_t, kArenaScratchpadBytes + kArenaAlign> ext_sp_b{};
    BindDefaultArenas(ext_slab_b.data(), ext_sp_b.data());
    ClearResidentRegions();
    RegisterResidentRegion(res_b.data(), res_b.size());
    CHECK(def.RestoreSnapshot(snap));

    std::uintptr_t restored_area = 0U;
    std::uintptr_t restored_self = 0U;
    std::memcpy(&restored_area, ext_sp_b.data() + 0x10U, sizeof(restored_area));
    std::memcpy(&restored_self, ext_sp_b.data() + 0x44U + kDelta1, sizeof(restored_self));
    CHECK(restored_area == reinterpret_cast<std::uintptr_t>(def.Resolve(0x80104100U)));
    CHECK(restored_self == reinterpret_cast<std::uintptr_t>(res_b.data() + 0x20U));
    CHECK(ext_sp_b[0x3FFU + kDelta2] == 0xE7U);

    ClearResidentRegions();
    BindDefaultArenas(nullptr, nullptr);
    CHECK(def.ExternalScratchpad().empty());
    SetActiveArenas(prev_active);
}

void TestExternalScratchpadSnapshotRoundTrip()
{
    alignas(16) std::array<std::uint8_t, kArenaTotalBytes> ext_slab{};
    alignas(16) std::array<std::uint8_t, kArenaScratchpadBytes + kArenaAlign> ext_sp{};
    BindDefaultArenas(ext_slab.data(), ext_sp.data());
    MemoryArenas* prev_active = SetActiveArenas(nullptr);
    MemoryArenas& def = *ActiveArenas();
#if CORE_PTR32
    constexpr std::size_t kDelta1 = 0U;
    constexpr std::size_t kDelta2 = 0U;
#else
    constexpr std::size_t kDelta1 = 4U;
    constexpr std::size_t kDelta2 = 8U;
#endif
    std::array<std::uint8_t, 128> res_a{};
    std::array<std::uint8_t, 128> res_b{};
    ClearResidentRegions();
    RegisterResidentRegion(res_a.data(), res_a.size());
    const auto area_ptr_a = reinterpret_cast<std::uintptr_t>(def.Resolve(0x80104100U));
    const auto self_ptr_a = reinterpret_cast<std::uintptr_t>(res_a.data() + 0x20U);
    std::memcpy(ext_sp.data() + 0x10U, &area_ptr_a, sizeof(area_ptr_a));
    std::memcpy(ext_sp.data() + 0x44U + kDelta1, &self_ptr_a, sizeof(self_ptr_a));
    ext_sp[0x3FFU + kDelta2] = 0xE7U;

    std::vector<std::uint8_t> snap;
    CHECK(def.CaptureSnapshot(snap));

    alignas(16) std::array<std::uint8_t, kArenaTotalBytes> ext_slab_b{};
    alignas(16) std::array<std::uint8_t, kArenaScratchpadBytes + kArenaAlign> ext_sp_b{};
    BindDefaultArenas(ext_slab_b.data(), ext_sp_b.data());
    ClearResidentRegions();
    RegisterResidentRegion(res_b.data(), res_b.size());
    CHECK(def.RestoreSnapshot(snap));

    std::uintptr_t restored_area = 0U;
    std::uintptr_t restored_self = 0U;
    std::memcpy(&restored_area, ext_sp_b.data() + 0x10U, sizeof(restored_area));
    std::memcpy(&restored_self, ext_sp_b.data() + 0x44U + kDelta1, sizeof(restored_self));
    CHECK(restored_area == reinterpret_cast<std::uintptr_t>(def.Resolve(0x80104100U)));
    CHECK(restored_self == reinterpret_cast<std::uintptr_t>(res_b.data() + 0x20U));
    CHECK(ext_sp_b[0x3FFU + kDelta2] == 0xE7U);

    ClearResidentRegions();
    BindDefaultArenas(nullptr, nullptr);
    SetActiveArenas(prev_active);
}

void TestCAbiAndAddressSpace()
{
    Console console;
    Console* prev = SetActiveConsole(&console);

    for (std::uint32_t i = 0; i < kArenaCount; ++i)
    {
        CHECK(Psx_ArenaBase(i) == console.arenas.Region(static_cast<ArenaId>(i)).data());
        CHECK(Psx_ArenaSize(i) == kArenaTable[i].size);
    }
    CHECK(Psx_ArenaBase(static_cast<std::uint32_t>(kArenaCount)) == nullptr);
    CHECK(Psx_ArenaSize(static_cast<std::uint32_t>(kArenaCount)) == 0U);
    CHECK(Psx_ScratchpadBase() == console.arenas.Scratchpad().data());

#if !CORE_PTR32
    // On 64-bit, HostPointer/GuestAddress route all 16 arenas and scratchpad through Console.
    for (std::size_t i = 0; i < kArenaCount; ++i)
    {
        const ArenaDesc& desc = kArenaTable[i];
        std::uint8_t* ptr = HostPointer(desc.ps1_base);
        CHECK(ptr == console.arenas.Region(desc.id).data());
        CHECK(GuestAddress(ptr) == desc.ps1_base);
    }
    std::uint8_t* sp = HostPointer(kScratchpadBase + 0x44U);
    CHECK(sp == console.arenas.Scratchpad().data() + 0x44U);
    CHECK(GuestAddress(sp) == kScratchpadBase + 0x44U);

    static const std::uint8_t s_static_data[4] = {1, 2, 3, 4};
    const std::uint32_t guest = PackableGuestAddress(&s_static_data[2]);
    CHECK(guest != 0U);
    CHECK(HostPointer(guest) == &s_static_data[2]);
    CHECK(PackableGuestAddress(nullptr) == 0U);

    std::array<std::uint8_t, 64> res_region{};
    ClearResidentRegions();
    RegisterResidentRegion(res_region.data(), res_region.size());
    const std::uint32_t res_guest = PackableGuestAddress(&res_region[24]);
    CHECK(res_guest == 0x40000018U);
    CHECK(HostPointer(res_guest) == &res_region[24]);
    CHECK(EncodeGpuTagAddress(&res_region[24]) == 0x40000018ULL);
    CHECK(DecodeGpuTagAddress(0x40000018ULL) == &res_region[24]);
    CHECK(EncodeGpuTagAddress(HostPointer(kArenaRangeBase + 0x10020U)) == 0x80020020ULL);
    CHECK(DecodeGpuTagAddress(0x80020020ULL) == HostPointer(kArenaRangeBase + 0x10020U));
    ClearResidentRegions();
#endif

    SetActiveConsole(prev);
}

} // namespace
} // namespace psx::test

int main()
{
    psx::test::TestSixteenArenas();
    psx::test::TestScratchpadAndSnapshot();
    psx::test::TestExternalScratchpadBinding();
    psx::test::TestExternalScratchpadSnapshotRoundTrip();
    psx::test::TestCAbiAndAddressSpace();
    if (psx::test::g_failures != 0)
    {
        std::fprintf(stderr, "arena_test: %d failure(s)\n", psx::test::g_failures);
        return 1;
    }
    return 0;
}
