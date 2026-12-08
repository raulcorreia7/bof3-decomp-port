#include "game/bof3_game.h"

#include "game/emi_loader.h"

#include "engine/game.h"
#include "engine/images.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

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

namespace bof3::generated
{
extern const std::span<const engine::ProgramImage> kProgramImages;
}

namespace bof3
{
namespace
{
constexpr std::size_t kEmiSlotCount = 887;
constexpr std::uint32_t kLogoMovieSectors = 1155;

bool OnBoot(psx::DiscSource& disc, engine::OverlayRegistry& overlays)
{
    const EmiLoaderBindings bindings{
        .exe_image_name = "exe/slus_004_22",
        .slot_lbas = g_EmiSlotLbas,
        .slot_count = kEmiSlotCount,
        .bytes_left = &g_EmiBytesLeft,
        .load_arg = &g_EmiLoadArg,
        .first_word = &g_EmiFirstWord,
        .step = &g_EmiStep,
        .entry_types = g_EmiEntryTypes,
        .load_to_ram = &EMI_LoadToRam,
        .load_compressed = &EMI_LoadCompressed,
    };
    return InstallEmiLoader(overlays, disc, bindings);
}

void RunMain()
{
    const auto begin = reinterpret_cast<std::uintptr_t>(&g_SysStartupReturn);
    const auto end = reinterpret_cast<std::uintptr_t>(&D_80190C60);
    if (end > begin)
    {
        std::memset(&g_SysStartupReturn, 0, end - begin);
    }
    SYS_Main();
}

}

const engine::Game& GameDescriptor()
{
    // NOLINTNEXTLINE(readability-identifier-naming)
    static const engine::Game kGame{
        .title = "Breath of Fire III",
        .short_name = "BOF III",
        .serial = "SLUS-00422",
        .region = "USA",
        .boot_exe = "SLUS_004.22",
        .config_name = "bof3",
        .is_pal = false,
        .logo_movie_path = "LOGO/CAPCOM30.STR",
        .logo_movie_sectors = kLogoMovieSectors,
        .overlays = generated::kProgramImages,
        .on_boot = &OnBoot,
        .main = &RunMain,
    };
    return kGame;
}

}
