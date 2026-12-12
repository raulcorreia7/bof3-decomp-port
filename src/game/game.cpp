#include "game/game.h"

#include "game/emi.h"
#include "game/native_runtime.h"
#include "psx/address_space.h"
#include "psx/arena.h"
#include "psx/video.h"

#include "machine/game.h"
#include "machine/images.h"
#include "machine/overlay_registry.h"

#include <array>
#include <cstddef>
#include <cstdint>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    extern const std::uint32_t g_EmiSlotLbas[];
    void SYS_Main(void);

    int Port_ViewportLeft(void)
    {
        return -psx::WidescreenHostExtraCols();
    }

    int Port_ViewportRight(void)
    {
        return psx::kRetailViewportWidth + psx::WidescreenHostExtraCols();
    }
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{
namespace
{
constexpr std::size_t kEmiSlotCount = 887;
constexpr std::uint32_t kLogoMovieSectors = 1155;
// ScratchPad grows to 0x408 bytes on 64-bit hosts; keep 64 bytes of slack past the 1 KiB PS1 size.
constexpr std::size_t kScratchpadHostSlack = 64U;
constexpr std::size_t kScratchpadBackingBytes = psx::kArenaScratchpadBytes + kScratchpadHostSlack;

alignas(psx::kArenaAlign) std::array<std::uint8_t, psx::kArenaTotalBytes> s_psx_arenas{};
alignas(psx::kArenaAlign) std::array<std::uint8_t, kScratchpadBackingBytes> s_psx_scratchpad{};

bool OnBoot(psx::IDiscSource& disc, machine::OverlayRegistry& overlays)
{
    s_psx_scratchpad.fill(0U);
    psx::ResetGuestRam();
    psx::BindDefaultArenas(s_psx_arenas.data(), s_psx_scratchpad.data());
    psx::ActiveArenas()->Reset();
    psx::ClearResidentRegions();
    for (const machine::StateRegion& region : NativeStateRegions())
    {
        psx::RegisterResidentRegion(static_cast<std::uint8_t*>(region.ResolvedPtr()),
                                    region.ResolvedSize());
    }
    NativeResetAll();
    overlays.SetSlotHooks(NativeSlotHooks());
    const EmiLoaderBindings bindings{
        .exe_image_name = "exe/slus_004_22",
        .slot_lbas = g_EmiSlotLbas,
        .slot_count = kEmiSlotCount,
        .step = NativeEmiStepPtr(),
    };
    return InstallEmiLoader(overlays, disc, bindings);
}

void RunMain()
{
    SYS_Main();
}

} // namespace

const machine::Game& GameDescriptor()
{
    // NOLINTNEXTLINE(readability-identifier-naming)
    static const machine::Game kGame{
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
        .overlays = NativeProgramImages(),
        .resident_state = NativeStateRegions(),
        .resident_pointers = NativePointerSpans(),
        .on_boot = &OnBoot,
        .main = &RunMain,
        .ui_skin = &Bof3UiSkinProvider(),
    };
    return kGame;
}

} // namespace bof3
