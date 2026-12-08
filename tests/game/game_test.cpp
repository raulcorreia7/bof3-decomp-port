#include "game/bof3_game.h"

#include "engine/game.h"
#include "engine/images.h"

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
    extern const engine::StateRegion bof3_resident_bss_regions[1] = {
        {bof3_slus_bss_1, sizeof(bof3_slus_bss_1)},
    };
    extern const std::size_t bof3_resident_bss_region_count = 1;

    void bof3_zero_resident_bss(void) {}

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

} // namespace bof3::test

int main()
{
    bof3::test::TestGameDescriptor();
    if (bof3::test::g_failures != 0)
    {
        return 1;
    }
    std::printf("game tests: all passed\n");
    return 0;
}
