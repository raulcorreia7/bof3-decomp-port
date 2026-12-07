#include "game/interface.h"

#include <cstdint>
#include <cstdio>
#include <string_view>
#include <type_traits>

#define CHECK(expr) ::bof3::test::Check((expr), #expr, __FILE__, __LINE__)

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int CheckGameInterfaceFromC(void);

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

namespace
{
void CheckMetadata(const GameInterface& game)
{
    CHECK(game.abi_version == BOF3_GAME_API_VERSION);
    CHECK(std::string_view(game.version_id) == "us");
    CHECK(std::string_view(game.serial) == "SLUS-00422");
    CHECK(std::string_view(game.region) == "USA");
    CHECK(std::string_view(game.boot_exe) == "SLUS_004.22");
    CHECK(std::string_view(game.exe_image_name) == "exe/slus_004_22");
    CHECK(std::string_view(game.logo_image_name) == "exe/logo");
    CHECK(std::string_view(game.logo_movie_path) == "LOGO/CAPCOM30.STR");
    CHECK(game.logo_movie_sectors == 1155U);
    CHECK(game.is_pal == 0);
}

void CheckBindings(const GameInterface& game)
{
    CHECK(game.emi_slot_lbas == g_EmiSlotLbas);
    CHECK(game.emi_slot_count == 887U);
    CHECK(game.bss_begin == &g_SysStartupReturn);
    CHECK(game.bss_end == &D_80190C60);
    CHECK(game.entry == &SYS_Main);
    CHECK(game.emi_bytes_left == &g_EmiBytesLeft);
    CHECK(game.emi_load_arg == &g_EmiLoadArg);
    CHECK(game.emi_first_word == &g_EmiFirstWord);
    CHECK(game.emi_step == &g_EmiStep);
    CHECK(game.emi_entry_types == g_EmiEntryTypes);
    CHECK(game.emi_load_to_ram == &EMI_LoadToRam);
    CHECK(game.emi_load_compressed == &EMI_LoadCompressed);
}
}

void TestGameInterface()
{
    static_assert(std::is_same_v<GameInterface, bof3_game_api_t>);
    const GameInterface* game = bof3_game_api();
    CHECK(game != nullptr);
    if (!game)
    {
        return;
    }
    CheckMetadata(*game);
    CheckBindings(*game);
    CHECK(CheckGameInterfaceFromC() == 1);
}

}

int main()
{
    bof3::test::TestGameInterface();
    if (bof3::test::g_failures != 0)
    {
        return 1;
    }
    std::printf("interface tests: all passed\n");
    return 0;
}
