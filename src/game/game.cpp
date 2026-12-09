#include "game/game.h"

#include "game/emi.h"
#include "psx/address_space.h"
#include "psx/arena.h"
#include "psx/video.h"

#include "machine/game.h"
#include "machine/images.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

constexpr std::uint32_t kSlusBss1Ps1Base = 0x80140000U;
constexpr std::size_t kSlusBss1Size = 0x9C00U;
constexpr std::uint32_t kSlusBss2Ps1Base = 0x80183B78U;
constexpr std::size_t kSlusBss2Size = 0x11C88U;
constexpr std::uint32_t kGameBssPs1Base = 0x80195800U;
constexpr std::size_t kGameBssSize = 0x38C00U;
constexpr std::uint32_t kOverlayBssPs1Base = 0x801CE400U;
constexpr std::size_t kOverlayBssSize = 0x30C00U;

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    extern const std::uint32_t g_EmiSlotLbas[];
    extern std::uint32_t g_EmiStep;
    extern std::uint8_t bof3_psx_arenas[];
    extern std::uint8_t bof3_psx_scratchpad[];
    extern std::uint8_t bof3_slus_bss_1[kSlusBss1Size];
    extern std::uint8_t bof3_slus_bss_2[kSlusBss2Size];
    extern std::uint8_t bof3_game_bss[kGameBssSize];
    extern std::uint8_t bof3_overlay_bss[kOverlayBssSize];
    extern const engine::StateRegion bof3_resident_bss_regions[];
    extern const std::size_t bof3_resident_bss_region_count;
    extern const engine::StatePointerSpan bof3_resident_pointer_spans[];
    extern const std::size_t bof3_resident_pointer_span_count;
    void bof3_zero_resident_bss(void);
    void bof3_fixup_overlay_entries(void);
    void SYS_Main(void);

    int Port_WidescreenExtraCols(void)
    {
        return psx::WidescreenHostExtraCols();
    }

    int Port_WidescreenRingInset(int inset)
    {
        constexpr int kColsPerTile = 40;
        const int extra = psx::WidescreenHostExtraCols();
        if (extra <= 0)
        {
            return inset;
        }
        return std::max(0, inset - ((extra + kColsPerTile - 1) / kColsPerTile));
    }

    int Port_WidescreenCellCullX(int sx)
    {
        constexpr int kCellMargin = 0x32;
        constexpr std::uint32_t kCellSpan = 0x1A5U;
        const int extra = psx::WidescreenHostExtraCols();
        const auto shifted = static_cast<std::uint16_t>(sx + kCellMargin + extra);
        const std::uint32_t limit = kCellSpan + (2U * static_cast<std::uint32_t>(extra));
        return shifted >= limit ? 1 : 0;
    }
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

bool OnBoot(psx::IDiscSource& disc, engine::OverlayRegistry& overlays)
{
    psx::BindDefaultArenas(bof3_psx_arenas, bof3_psx_scratchpad);
    psx::ActiveArenas()->Reset();
    psx::ClearBssSlabs();
    psx::RegisterBssSlab(kSlusBss1Ps1Base, bof3_slus_bss_1, sizeof(bof3_slus_bss_1));
    psx::RegisterBssSlab(kSlusBss2Ps1Base, bof3_slus_bss_2, sizeof(bof3_slus_bss_2));
    psx::RegisterBssSlab(kGameBssPs1Base, bof3_game_bss, sizeof(bof3_game_bss));
    psx::RegisterBssSlab(kOverlayBssPs1Base, bof3_overlay_bss, sizeof(bof3_overlay_bss));
    psx::ClearResidentRegions();
    for (std::size_t i = 0; i < bof3_resident_bss_region_count; ++i)
    {
        const engine::StateRegion& region = bof3_resident_bss_regions[i];
        psx::RegisterResidentRegion(static_cast<std::uint8_t*>(region.ResolvedPtr()),
                                    region.ResolvedSize());
    }
    bof3_fixup_overlay_entries();
    const EmiLoaderBindings bindings{
        .exe_image_name = "exe/slus_004_22",
        .slot_lbas = g_EmiSlotLbas,
        .slot_count = kEmiSlotCount,
        .step = &g_EmiStep,
    };
    return InstallEmiLoader(overlays, disc, bindings);
}

void RunMain()
{
    bof3_zero_resident_bss();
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
        .logo_exe_path = "LOGO/LOGO.EXE",
        .logo_movie_path = "LOGO/CAPCOM30.STR",
        .logo_movie_sectors = kLogoMovieSectors,
        .battle_image_prefix = "emi/battle/",
        .boss_image_prefix = "emi/boss/",
        .area_image_prefix = "emi/world",
        .overlays = generated::kProgramImages,
        .resident_state = {bof3_resident_bss_regions, bof3_resident_bss_region_count},
        .resident_pointers = {bof3_resident_pointer_spans, bof3_resident_pointer_span_count},
        .on_boot = &OnBoot,
        .main = &RunMain,
        .ui_skin = &Bof3UiSkinProvider(),
    };
    return kGame;
}

}
