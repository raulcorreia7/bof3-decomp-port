#include "psx/arena.h"
#include "psx/console.h"
#include "psx/psyq/libgpu.h"
#include "psx/psyq/libgte.h"
#include "psx/psyq/libspu.h"
#include "psx/video.h"

#include "../test_util.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

namespace psx::test
{
namespace
{

int g_failures = 0;

void Check(bool ok, const char* expr, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, expr);
        ++g_failures;
    }
}

std::vector<std::uint32_t> s_gp0_words;

void RecordGp0Packet(std::span<const std::uint32_t> words)
{
    s_gp0_words.insert(s_gp0_words.end(), words.begin(), words.end());
}

void TestDrawOTagChain()
{
    auto console_owner = test_util::MakeOnHeap<Console>();
    Console& console = *console_owner;
    Console* prev = SetActiveConsole(&console);

    std::array<OT_TYPE, 4> ot{};
    ClearOTagR(ot.data(), static_cast<int>(ot.size()));
    CHECK(isendprim(ot.data()));

    POLY_FT4 quad{};
    TILE tile{};
    SetPolyFT4(&quad);
    setRGB0(&quad, 0x11U, 0x22U, 0x33U);
    setXY4(&quad, 1, 2, 3, 4, 5, 6, 7, 8);
    SetTile(&tile);
    setRGB0(&tile, 0xAAU, 0xBBU, 0xCCU);
    setXY0(&tile, 10, 20);
    setWH(&tile, 32, 16);

    AddPrim(&ot[1], &quad);
    AddPrim(&ot[2], &tile);

    s_gp0_words.clear();
    SetGp0PacketObserver(&RecordGp0Packet);
    DrawOTag(&ot[3]);
    CHECK(s_gp0_words.size() == 12U);
    CHECK((s_gp0_words[0] >> 24U) == 0x60U);
    CHECK((s_gp0_words[3] >> 24U) == 0x2CU);

    s_gp0_words.clear();
    DrawPrim(&tile);
    CHECK(s_gp0_words.size() == 3U);
    CHECK((s_gp0_words[0] >> 24U) == 0x60U);

    SetGp0PacketObserver(nullptr);
    SetActiveConsole(prev);
}

void TestPortableMacros()
{
    auto console_owner = test_util::MakeOnHeap<Console>();
    Console& console = *console_owner;
    Console* prev = SetActiveConsole(&console);

    POLY_FT4 quad{};
    TILE tile{};
    setPolyFT4(&quad);
    setRGB0(&quad, 0x11U, 0x22U, 0x33U);
    setTile(&tile);
    setRGB0(&tile, 0xAAU, 0xBBU, 0xCCU);

    std::array<OT_TYPE, 2> macro_ot{};
    ClearOTagR(macro_ot.data(), static_cast<int>(macro_ot.size()));
    addPrim(macro_ot.data(), &quad);
    addPrim(&macro_ot[1], &tile);
    CHECK(nextPrim(&macro_ot[1]) == &tile);
    CHECK(nextPrim(&tile) == macro_ot.data());
    CHECK(nextPrim(macro_ot.data()) == &quad);
    CHECK(isendprim(&quad));

    s_gp0_words.clear();
    SetGp0PacketObserver(&RecordGp0Packet);
    DrawOTag(&macro_ot[1]);
    CHECK(s_gp0_words.size() == 12U);
    SetGp0PacketObserver(nullptr);

    catPrim(&quad, &tile);
    termPrim(&tile);
    CHECK(nextPrim(&quad) == &tile);
    CHECK(isendprim(&tile));
    CHECK(nextPrim(&tile) == nullptr);

    SetActiveConsole(prev);
}

void TestArenaOrderingTableUsesGuestAddresses()
{
    auto console_owner = test_util::MakeOnHeap<Console>();
    Console& console = *console_owner;
    Console* prev = SetActiveConsole(&console);

    const std::span<std::uint8_t> prim_arena = console.arenas.Region(ArenaId::GfxPrim);
    auto* ot = reinterpret_cast<OT_TYPE*>(prim_arena.data());
    auto* quad = reinterpret_cast<POLY_FT4*>(prim_arena.data() + 0x100U);
    auto* tile = reinterpret_cast<TILE*>(prim_arena.data() + 0x200U);

    ClearOTagR(ot, 4);
    CHECK(isendprim(&ot[0]));
    CHECK(getaddr(&ot[1]) == 0x80020000ULL);
    CHECK(getaddr(&ot[2]) == 0x80020008ULL);
    CHECK(getaddr(&ot[3]) == 0x80020010ULL);

    SetPolyFT4(quad);
    setRGB0(quad, 0x11U, 0x22U, 0x33U);
    SetTile(tile);
    setRGB0(tile, 0xAAU, 0xBBU, 0xCCU);

    AddPrim(&ot[1], quad);
    AddPrim(&ot[2], tile);
    CHECK(getaddr(&ot[1]) == 0x80020100ULL);
    CHECK(getaddr(quad) == 0x80020000ULL);
    CHECK(getaddr(&ot[2]) == 0x80020200ULL);
    CHECK(getaddr(tile) == 0x80020008ULL);

    s_gp0_words.clear();
    SetGp0PacketObserver(&RecordGp0Packet);
    DrawOTag(&ot[3]);
    CHECK(s_gp0_words.size() == 12U);
    CHECK((s_gp0_words[0] >> 24U) == 0x60U);
    CHECK((s_gp0_words[3] >> 24U) == 0x2CU);
    SetGp0PacketObserver(nullptr);

    SetActiveConsole(prev);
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

void TestFourByteAlignedGpuPackets()
{
    auto console_owner = test_util::MakeOnHeap<Console>();
    Console& console = *console_owner;
    Console* prev = SetActiveConsole(&console);

    const std::span<std::uint8_t> prim_arena = console.arenas.Region(ArenaId::GfxPrim);
    auto* ot = reinterpret_cast<OT_TYPE*>(prim_arena.data() + 0x04U);
    auto* quad = reinterpret_cast<POLY_FT4*>(prim_arena.data() + 0x104U);
    auto* twin = reinterpret_cast<DR_TWIN*>(prim_arena.data() + 0x204U);
    auto* mode = reinterpret_cast<DR_MODE*>(prim_arena.data() + 0x304U);

    ClearOTagR(ot, 2);
    SetPolyFT4(quad);
    RECT tw{0, 0, 0, 0};
    SetTexWindow(twin, &tw);
    SetDrawMode(mode, 0, 1, 0, &tw);
    AddPrim(&ot[0], quad);
    AddPrim(&ot[1], twin);
    AddPrim(&ot[1], mode);

    s_gp0_words.clear();
    SetGp0PacketObserver(&RecordGp0Packet);
    DrawOTag(&ot[1]);
    CHECK(s_gp0_words.size() == 13U);
    SetGp0PacketObserver(nullptr);

    SetActiveConsole(prev);
}

void TestSpuVoiceAttrLp64Abi()
{
    auto console_owner = test_util::MakeOnHeap<Console>();
    Console& console = *console_owner;
    Console* prev = SetActiveConsole(&console);
    SpuInit();

    SpuVoiceAttr in{};
    in.voice = SPU_0CH;
    in.mask = SPU_VOICE_VOLL | SPU_VOICE_VOLR | SPU_VOICE_PITCH | SPU_VOICE_WDSA | SPU_VOICE_LSAX |
              SPU_VOICE_ADSR_ADSR1 | SPU_VOICE_ADSR_ADSR2;
    in.volume.left = 0x1234;
    in.volume.right = 0x2345;
    in.pitch = 0x1000U;
    in.addr = 0x1010U;
    in.loop_addr = 0x1020U;
    in.adsr1 = 0x00FFU;
    in.adsr2 = 0x1FC0U;
    SpuSetVoiceAttr(&in);

    CHECK(console.spu.ReadReg(0x00U) == 0x1234U);
    CHECK(console.spu.ReadReg(0x02U) == 0x2345U);
    CHECK(console.spu.ReadReg(0x04U) == 0x1000U);
    CHECK(console.spu.ReadReg(0x06U) == (0x1010U >> 3U));
    CHECK(console.spu.ReadReg(0x08U) == 0x00FFU);
    CHECK(console.spu.ReadReg(0x0AU) == 0x1FC0U);
    CHECK(console.spu.ReadReg(0x0EU) == (0x1020U >> 3U));

    SetActiveConsole(prev);
}

} // namespace

int RunOtAbiTest()
{
    TestDrawOTagChain();
    TestPortableMacros();
    TestArenaOrderingTableUsesGuestAddresses();
    TestGteLp64Abi();
    TestFourByteAlignedGpuPackets();
    TestSpuVoiceAttrLp64Abi();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "gfx_arena_test: %d failure(s)\n", g_failures);
        return 1;
    }
    return 0;
}

} // namespace psx::test

int main()
{
    return psx::test::RunOtAbiTest();
}
