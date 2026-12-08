#include "game/bof3_game.h"
#include "game/lz77.h"
#include "psx/address_space.h"
#include "psx/arena.h"

#include "engine/game.h"
#include "engine/images.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

#define CHECK(expr) ::bof3::test::Check((expr), #expr, __FILE__, __LINE__)

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    extern const std::uint32_t g_EmiSlotLbas[2] = {10, 20};
    std::uint32_t g_EmiStep = 0;
    std::uint8_t bof3_psx_arenas[1]{};
    std::uint8_t bof3_psx_scratchpad[1]{};
    std::uint8_t bof3_slus_bss_1[0x9C00]{};
    std::uint8_t bof3_slus_bss_2[0x11C88]{};
    std::uint8_t bof3_game_bss[0x38C00]{};
    std::uint8_t bof3_overlay_bss[0x30C00]{};
    extern const engine::StateRegion bof3_resident_bss_regions[1] = {
        {bof3_slus_bss_1, sizeof(bof3_slus_bss_1)},
    };
    extern const std::size_t bof3_resident_bss_region_count = 1;

    void bof3_zero_resident_bss(void) {}

    void bof3_fixup_overlay_entries(void) {}

    void SYS_Main(void) {}
}

// NOLINTEND(readability-identifier-naming)

namespace bof3::generated
{
extern const std::span<const engine::ProgramImage> kProgramImages{};
}

namespace bof3::test
{
inline int g_failures = 0;

inline void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

void TestGameDescriptor()
{
    const engine::Game& game = bof3::GameDescriptor();
    CHECK(game.title == "Breath of Fire III");
    CHECK(game.short_name == "BOF III");
    CHECK(game.serial == "SLUS-00422");
    CHECK(game.region == "USA");
    CHECK(game.config_name == "bof3");
    CHECK(!game.is_pal);
    CHECK(game.logo_movie_path == "LOGO/CAPCOM30.STR");
    CHECK(game.logo_movie_sectors == 1155U);
    CHECK(game.on_boot != nullptr);
    CHECK(game.main != nullptr);
}

struct Lz77Fixture
{
    std::vector<std::uint8_t> stream = {0x00U, 0x00U, 0x00U, 0x00U, 0xFFU, 0xFFU};
    std::vector<std::uint8_t> expected;

    void PushLiteral(std::span<const std::uint8_t> bytes)
    {
        if (bytes.size() < 16U)
        {
            stream.push_back(static_cast<std::uint8_t>(0x20U - bytes.size()));
        }
        else
        {
            stream.push_back(0x10U);
            stream.push_back(static_cast<std::uint8_t>(bytes.size() - 16U));
        }
        stream.insert(stream.end(), bytes.begin(), bytes.end());
        expected.insert(expected.end(), bytes.begin(), bytes.end());
    }

    void PadStreamTo(std::size_t target_pos, std::uint8_t fill)
    {
        while (stream.size() < target_pos)
        {
            const std::size_t rem = target_pos - stream.size();
            const std::size_t count = rem >= 18U ? std::min<std::size_t>(rem - 2U, 200U)
                                                 : std::min<std::size_t>(rem - 1U, 15U);
            CHECK(rem >= 2U);
            const std::vector<std::uint8_t> chunk(count, fill);
            PushLiteral(chunk);
        }
    }

    void PushExpectedBackref(std::size_t dist, std::size_t count)
    {
        for (std::size_t i = 0; i < count; ++i)
        {
            expected.push_back(expected[expected.size() - dist]);
        }
    }
};

Lz77Fixture BuildMultiWindowLz77Fixture()
{
    Lz77Fixture fix;

    // Short literal + overlapping RLE back-reference (dist=1, len=4 -> 7 copies of 'D').
    const std::uint8_t seed[4] = {'A', 'B', 'C', 'D'};
    fix.PushLiteral(seed);
    fix.stream.insert(fix.stream.end(), {0xE4U, 0xFFU});
    fix.PushExpectedBackref(1U, 7U);

    // Window 0 -> 1 boundary: LiteralTail (10-byte literal starting at offset 1020).
    fix.PadStreamTo(1020U, 0x31U);
    const std::uint8_t split_lit[10] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U};
    fix.PushLiteral(split_lit);
    CHECK(fix.stream.size() == 1031U);

    // Window 1 -> 2 boundary: MatchOffset (ctrl at offset 2047, dist byte at 2048).
    fix.PadStreamTo(2047U, 0x32U);
    fix.stream.insert(fix.stream.end(), {0xE2U, 0xFCU});
    fix.PushExpectedBackref(4U, 5U);
    CHECK(fix.stream.size() == 2049U);

    // Window 2 -> 3 boundary: MatchLength (ctrl at 3070, dist byte at 3071, ext len at 3072).
    fix.PadStreamTo(3070U, 0x33U);
    fix.stream.insert(fix.stream.end(), {0xEFU, 0xFFU, 0x05U});
    fix.PushExpectedBackref(1U, 23U);
    CHECK(fix.stream.size() == 3073U);

    // Window 3 -> 4 boundary: LiteralLength (ctrl 0x10 at 4095, ext len at 4096).
    fix.PadStreamTo(4095U, 0x34U);
    const std::uint8_t tail_lit[18] = {0x60U, 0x61U, 0x62U, 0x63U, 0x64U, 0x65U,
                                       0x66U, 0x67U, 0x68U, 0x69U, 0x6AU, 0x6BU,
                                       0x6CU, 0x6DU, 0x6EU, 0x6FU, 0x70U, 0x71U};
    fix.PushLiteral(tail_lit);
    fix.stream.push_back(0xFFU);
    return fix;
}

void TestLz77DecodeAcrossScratchpadWindows()
{
    psx::MemoryArenas* const arenas = psx::ActiveArenas();
    arenas->Reset();
    bof3::ResetLz77Decoder();

    const Lz77Fixture fix = BuildMultiWindowLz77Fixture();
    std::vector<std::uint8_t> decoded(fix.expected.size() + 16U, 0xAAU);
    LZ77_DecodeBegin(decoded.data());

    std::int32_t rc = 0;
    const std::size_t windows = (fix.stream.size() + 0x3FFU) / 0x400U;
    for (std::size_t w = 0; w < windows; ++w)
    {
        const std::span<std::uint8_t> sp = arenas->Scratchpad();
        std::memset(sp.data(), 0, sp.size());
        const std::size_t off = w * 0x400U;
        const std::size_t chunk = std::min<std::size_t>(0x400U, fix.stream.size() - off);
        std::memcpy(sp.data(), fix.stream.data() + off, chunk);
        rc = LZ77_DecodeStep();
        CHECK(w + 1U == windows || rc == 0);
    }

    CHECK(rc == 15);
    CHECK(std::memcmp(decoded.data(), fix.expected.data(), fix.expected.size()) == 0);
    CHECK(decoded[fix.expected.size()] == 0xAAU);
}

void TestBssSlabHostPointerMapping()
{
    psx::ClearBssSlabs();
    psx::RegisterBssSlab(0x80140000U, bof3_slus_bss_1, sizeof(bof3_slus_bss_1));
    CHECK(psx::HostPointer(0x80144F5AU) == bof3_slus_bss_1 + 0x4F5AU);
    CHECK(psx::GuestAddress(bof3_slus_bss_1 + 0x4F5AU) == 0x80144F5AU);
    psx::ClearBssSlabs();
}

} // namespace bof3::test

int main()
{
    bof3::test::TestGameDescriptor();
    bof3::test::TestLz77DecodeAcrossScratchpadWindows();
    bof3::test::TestBssSlabHostPointerMapping();
    if (bof3::test::g_failures != 0)
    {
        return 1;
    }
    std::printf("game tests: all passed\n");
    return 0;
}
