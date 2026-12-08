#include "game/bof3_game.h"

#include "engine/game.h"
#include "engine/images.h"

#include <cstdint>
#include <cstdio>
#include <span>

#define CHECK(expr) ::bof3::test::Check((expr), #expr, __FILE__, __LINE__)

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::uint32_t g_SysStartupReturn = 0;
    std::uint32_t D_80190C60 = 0;
    extern const std::uint32_t g_EmiSlotLbas[2] = {10, 20};

    void SYS_Main(void) {}

    volatile std::uint32_t g_EmiBytesLeft = 0;
    volatile std::uint32_t g_EmiLoadArg = 0;
    volatile std::uint32_t g_EmiFirstWord = 0;
    std::uint32_t g_EmiStep = 0;
    std::uint32_t g_EmiEntryTypes[3] = {0, 0, 0};

    void EMI_LoadToRam(void) {}

    void EMI_LoadCompressed(void) {}
}

// NOLINTEND(readability-identifier-naming)

namespace psx
{
void RouteCodeBytes(std::uint32_t /*begin*/, std::uint32_t /*end*/) {}
}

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
    CHECK(game.boot_exe == "SLUS_004.22");
    CHECK(game.config_name == "bof3");
    CHECK(!game.is_pal);
    CHECK(game.logo_movie_path == "LOGO/CAPCOM30.STR");
    CHECK(game.logo_movie_sectors == 1155U);
    CHECK(game.on_boot != nullptr);
    CHECK(game.main != nullptr);
}

}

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
