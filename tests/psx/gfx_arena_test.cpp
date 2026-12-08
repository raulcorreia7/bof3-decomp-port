#include "psx/console.h"
#include "psx/gfx_arena.h"
#include "psx/psyq/libgpu.h"
#include "psx/psyq/libgte.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

// Static layout invariants on both 32-bit and 64-bit targets:
// The DMA tag word (addr:24 + len:8) is strictly 4 bytes, P_TAG is 8 bytes (tag + P_CODE),
// and every primitive matches its exact PS1 byte size.
static_assert(offsetof(P_TAG, r0) == 4);
static_assert(sizeof(P_TAG) == 8 && offsetof(P_TAG, code) == 7);
static_assert(sizeof(POLY_FT4) == 40 && sizeof(POLY_FT4::tag) == 4);
static_assert(sizeof(POLY_F4) == 24 && sizeof(POLY_F4::tag) == 4);
static_assert(sizeof(DR_MODE) == 12 && sizeof(DR_MODE::tag) == 4);

namespace psx
{
using Gp0PacketObserverFn = void (*)(const std::uint32_t* words, std::uint32_t count);
void SetGp0PacketObserver(Gp0PacketObserverFn observer) noexcept;
}

namespace
{
std::vector<std::uint32_t> s_gp0_words;

void RecordGp0Packet(const std::uint32_t* words, std::uint32_t count)
{
    for (std::uint32_t i = 0; i < count; ++i)
    {
        s_gp0_words.push_back(words[i]);
    }
}
}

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

void TestArenaOffsetEncoding()
{
    GfxPacketArena arena;
    CHECK(GfxPacketArena::Capacity() == std::size_t{8U} * 1024U * 1024U);
    CHECK(arena.UsedBytes() == 0U);
    CHECK(arena.FallbackCount() == 0U);

    auto* p0 = static_cast<POLY_FT4*>(arena.Allocate(sizeof(POLY_FT4)));
    auto* p1 = static_cast<POLY_FT4*>(arena.Allocate(sizeof(POLY_FT4)));
    CHECK(p0 != nullptr && p1 != nullptr && p0 != p1);
    CHECK(arena.Contains(p0) && arena.Contains(p1));

    const std::uint32_t a0 = arena.Encode(p0);
    const std::uint32_t a1 = arena.Encode(p1);
    CHECK((a0 & GfxPacketArena::kFallbackBit) == 0U);
    CHECK((a1 & GfxPacketArena::kFallbackBit) == 0U);
    CHECK(a0 == 0U);
    CHECK(a1 == 48U); // 40 bytes rounded up to 16-byte alignment
    CHECK(arena.Decode(a0) == p0);
    CHECK(arena.Decode(a1) == p1);
    CHECK(arena.FallbackCount() == 0U);

    // High-offset encoding near the top of the 8 MiB arena.
    const std::uint8_t* tail = arena.Data() + GfxPacketArena::kArenaBytes - 16U;
    const std::uint32_t tail_addr = arena.Encode(tail);
    CHECK((tail_addr & GfxPacketArena::kFallbackBit) == 0U);
    CHECK(tail_addr == GfxPacketArena::kArenaBytes - 16U);
    CHECK(arena.Decode(tail_addr) == tail);

    // Terminator and nullptr handling.
    CHECK(arena.Encode(nullptr) == GfxPacketArena::kTermAddr);
    CHECK(arena.Decode(GfxPacketArena::kTermAddr) == nullptr);
}

void TestFallbackTable()
{
    GfxPacketArena arena;
    std::array<DR_MODE, GfxPacketArena::kFallbackSlots + 2U> stack_prims{};

    // Fill all 64 fallback slots and verify deduplication.
    for (std::size_t i = 0; i < GfxPacketArena::kFallbackSlots; ++i)
    {
        const std::uint32_t encoded = arena.Encode(&stack_prims[i]);
        CHECK((encoded & GfxPacketArena::kFallbackBit) != 0U);
        CHECK((encoded & GfxPacketArena::kOffsetMask) == static_cast<std::uint32_t>(i));
        CHECK(arena.Decode(encoded) == &stack_prims[i]);
        // Re-encoding the same pointer must reuse the existing slot.
        CHECK(arena.Encode(&stack_prims[i]) == encoded);
    }
    CHECK(arena.FallbackCount() == GfxPacketArena::kFallbackSlots);

    // Overflow slot safely returns the OT terminator.
    const std::uint32_t overflow = arena.Encode(&stack_prims[GfxPacketArena::kFallbackSlots]);
    CHECK(overflow == GfxPacketArena::kTermAddr);

    // ResetFallback clears all slots without disturbing the arena cursor.
    const void* in_arena = arena.Allocate(64U);
    CHECK(in_arena != nullptr && arena.UsedBytes() == 64U);
    arena.ResetFallback();
    CHECK(arena.FallbackCount() == 0U);
    CHECK(arena.UsedBytes() == 64U);
    CHECK(arena.Decode(GfxPacketArena::kFallbackBit) == nullptr);

    // After reset, slot 0 is reusable.
    const std::uint32_t fresh = arena.Encode(stack_prims.data());
    CHECK(fresh == GfxPacketArena::kFallbackBit);
    CHECK(arena.Decode(fresh) == stack_prims.data());

    // Snapshot round-trip preserves cursor and arena payload and rejects truncated data.
    std::vector<std::uint8_t> snap;
    CHECK(arena.CaptureSnapshot(snap));
    CHECK(GfxPacketArena::ValidateSnapshot(snap));
    CHECK(!GfxPacketArena::ValidateSnapshot(std::span<const std::uint8_t>(snap.data(), 2U)));
    arena.Reset();
    CHECK(arena.UsedBytes() == 0U);
    CHECK(arena.RestoreSnapshot(snap));
    CHECK(arena.UsedBytes() == 64U);
    CHECK(arena.FallbackCount() == 0U);
}

void TestDrawOTagChain()
{
    Console console;
    Console* prev = SetActiveConsole(&console);

    std::array<std::uint32_t, 4> ot{};
    ClearOTagR(ot.data(), static_cast<int>(ot.size()));
    CHECK(isendprim(ot.data()));

    auto* quad = static_cast<POLY_FT4*>(console.gfx_arena.Allocate(sizeof(POLY_FT4)));
    auto* tile = static_cast<TILE*>(console.gfx_arena.Allocate(sizeof(TILE)));
    CHECK(quad != nullptr && tile != nullptr);
    std::memset(quad, 0, sizeof(*quad));
    std::memset(tile, 0, sizeof(*tile));

    SetPolyFT4(quad);
    setRGB0(quad, 0x11U, 0x22U, 0x33U);
    setXY4(quad, 1, 2, 3, 4, 5, 6, 7, 8);
    SetTile(tile);
    setRGB0(tile, 0xAAU, 0xBBU, 0xCCU);
    setXY0(tile, 10, 20);
    setWH(tile, 32, 16);

    DR_MODE mode{};
    SetDrawMode(&mode, 1, 0, 0x000AU, nullptr);

    AddPrim(&ot[2], quad);
    AddPrim(&ot[1], &mode);
    AddPrim(ot.data(), tile);

    SetGp0PacketObserver(RecordGp0Packet);
    s_gp0_words.clear();
    DrawOTag(&ot[3]);

    CHECK(s_gp0_words.size() == 14U);
    if (s_gp0_words.size() == 14U)
    {
        CHECK((s_gp0_words[0] >> 24U) == 0x2CU);
        CHECK((s_gp0_words[9] >> 24U) == 0xE1U);
        CHECK((s_gp0_words[11] >> 24U) == 0x60U);
    }

    CatPrim(quad, tile);
    termPrim(tile);
    CHECK(isendprim(tile));
    s_gp0_words.clear();
    DrawOTag(reinterpret_cast<std::uint32_t*>(quad));
    CHECK(s_gp0_words.size() == 12U);
    SetGp0PacketObserver(nullptr);

    SetActiveConsole(prev);
}

void TestPortableMacros()
{
#if defined(PSYQ_PORTABLE_PTAG) && PSYQ_PORTABLE_PTAG
    Console console;
    Console* prev = SetActiveConsole(&console);

    auto* quad = static_cast<POLY_FT4*>(console.gfx_arena.Allocate(sizeof(POLY_FT4)));
    auto* tile = static_cast<TILE*>(console.gfx_arena.Allocate(sizeof(TILE)));
    CHECK(quad != nullptr && tile != nullptr);
    SetPolyFT4(quad);
    SetTile(tile);

    DR_MODE mode{};
    SetDrawMode(&mode, 1, 0, 0x000AU, nullptr);

    std::array<std::uint32_t, 2> macro_ot{};
    ClearOTagR(macro_ot.data(), static_cast<int>(macro_ot.size()));
    addPrim(&macro_ot[1], quad);
    addPrim(macro_ot.data(), &mode);
    CHECK(nextPrim(&macro_ot[1]) == quad);
    CHECK(nextPrim(macro_ot.data()) == &mode);
    CHECK(isendprim(&mode));
    SetGp0PacketObserver(RecordGp0Packet);
    s_gp0_words.clear();
    DrawOTag(&macro_ot[1]);
    CHECK(s_gp0_words.size() == 11U);
    SetGp0PacketObserver(nullptr);

    catPrim(quad, tile);
    termPrim(tile);
    CHECK(nextPrim(quad) == tile);
    CHECK(isendprim(tile));
    CHECK(nextPrim(tile) == nullptr);

    SetActiveConsole(prev);
#endif
}

void TestGteLp64Abi()
{
    InitGeom();
    CHECK(ratan2(-148, 85) == -684);
    CHECK(ratan2(148, 85) == 684);
    CHECK(ratan2(-148, -85) == -1364);
    CHECK(ratan2(148, -85) == 1364);
    CHECK(SquareRoot0(144) == 12);
    CHECK(SquareRoot0(0) == 0);
    SetGeomScreen(512);
    CHECK(ReadGeomScreen() == 512);
    CHECK(AverageZ3(120, 240, 360) == 59);
    CHECK(AverageZ4(100, 200, 300, 400) == 62);
    MATRIX mat{};
    mat.m[0][0] = ONE;
    mat.m[1][1] = ONE;
    mat.m[2][2] = ONE;
    (void)RotMatrixY(-1024, &mat);
    CHECK(mat.m[0][0] == 0);
    CHECK(mat.m[0][2] == -4096);
    CHECK(mat.m[2][0] == 4096);
}

}
}

int main()
{
    psx::test::TestArenaOffsetEncoding();
    psx::test::TestFallbackTable();
    psx::test::TestDrawOTagChain();
    psx::test::TestPortableMacros();
    psx::test::TestGteLp64Abi();
    if (psx::test::g_failures != 0)
    {
        std::fprintf(stderr, "gfx_arena_test: %d failure(s)\n", psx::test::g_failures);
        return 1;
    }
    return 0;
}
