#include "game/interface.h"

#include <cstddef>
#include <cstdint>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    extern std::uint32_t g_SysStartupReturn;
    extern std::uint32_t D_80190C60;
    extern const std::uint32_t g_EmiSlotLbas[];
    void SYS_Main(void);

    extern volatile std::uint32_t g_EmiBytesLeft;
    extern volatile std::uint32_t g_EmiLoadArg;
    extern volatile std::uint32_t g_EmiFirstWord;
    extern std::uint32_t g_EmiStep;
    extern std::uint32_t g_EmiEntryTypes[];
    void EMI_LoadToRam(void);
    void EMI_LoadCompressed(void);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr std::size_t kUsaEmiSlotCount = 887;
constexpr std::uint32_t kUsaLogoMovieSectors = 1155;

const bof3_game_api_t kUsaApi = {
    .abi_version = BOF3_GAME_API_VERSION,
    .version_id = "us",
    .serial = "SLUS-00422",
    .region = "USA",
    .boot_exe = "SLUS_004.22",
    .exe_image_name = "exe/slus_004_22",
    .logo_image_name = "exe/logo",
    .logo_movie_path = "LOGO/CAPCOM30.STR",
    .logo_movie_sectors = kUsaLogoMovieSectors,
    .is_pal = 0,
    .emi_slot_lbas = g_EmiSlotLbas,
    .emi_slot_count = kUsaEmiSlotCount,
    .bss_begin = &g_SysStartupReturn,
    .bss_end = &D_80190C60,
    .entry = &SYS_Main,
    .emi_bytes_left = &g_EmiBytesLeft,
    .emi_load_arg = &g_EmiLoadArg,
    .emi_first_word = &g_EmiFirstWord,
    .emi_step = &g_EmiStep,
    .emi_entry_types = g_EmiEntryTypes,
    .emi_load_to_ram = &EMI_LoadToRam,
    .emi_load_compressed = &EMI_LoadCompressed,
};
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" const bof3_game_api_t* bof3_game_api(void)
{
    return &kUsaApi;
}

// NOLINTEND(readability-identifier-naming)
