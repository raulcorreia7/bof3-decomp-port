#include "game/game.h"
#include "psx/address_space.h"

#include "machine/game.h"
#include "machine/images.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>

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
    extern const engine::StatePointerSpan bof3_resident_pointer_spans[1] = {
        {0U, 0U, 0U, 0U},
    };
    extern const std::size_t bof3_resident_pointer_span_count = 0;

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
    bof3::test::TestBssSlabHostPointerMapping();
    if (bof3::test::g_failures != 0)
    {
        return 1;
    }
    std::printf("game tests: all passed\n");
    return 0;
}
