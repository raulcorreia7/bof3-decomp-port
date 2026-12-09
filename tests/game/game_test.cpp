#include "game/emi.h"
#include "game/game.h"
#include "psx/address_space.h"
#include "psx/disc.h"
#include "psx/video.h"

#include "core/endian.h"
#include "machine/game.h"
#include "machine/images.h"
#include "machine/ui_skin.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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
    extern const engine::StatePointerSpan bof3_resident_pointer_spans[1] = {
        {0U, 0U, 0U, 0U},
    };
    extern const std::size_t bof3_resident_pointer_span_count = 0;

    void bof3_zero_resident_bss(void) {}

    void bof3_fixup_overlay_entries(void) {}

    void SYS_Main(void) {}

    int Port_WidescreenExtraCols(void);
    int Port_WidescreenRingInset(int inset);
    int Port_WidescreenCellCullX(int sx);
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
    CHECK(game.ui_skin != nullptr);
}

std::vector<std::uint8_t> MakeSyntheticFirstEmi()
{
    constexpr std::uint32_t kSec = 0x800U;
    constexpr std::uint32_t kFontSecs = 16U;
    constexpr std::uint32_t kFrameSecs = 16U;
    constexpr std::uint32_t kTotalSecs = 1U + kFontSecs + kFrameSecs + 2U;
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(kTotalSecs) * kSec, 0U);
    core::WriteInt<std::uint32_t, false>(buf.data(), 4U);
    std::memcpy(buf.data() + 8U, "MATH_TBL", 8U);
    auto write_toc = [&](std::size_t idx, std::uint32_t sz, std::uint32_t arg, std::uint16_t type)
    {
        std::uint8_t* p = buf.data() + (idx * 16U);
        core::WriteInt<std::uint32_t, false>(p, sz);
        core::WriteInt<std::uint32_t, false>(p + 4U, arg);
        core::WriteInt<std::uint16_t, false>(p + 12U, type);
    };
    write_toc(1U, kFontSecs * kSec, 0x1E000200U, 3U);
    write_toc(2U, kFrameSecs * kSec, 0x1C080200U, 3U);
    write_toc(3U, 512U, 0x80033800U, 0U);
    write_toc(4U, 512U, 0x80033A00U, 0U);
    // Fill font & frame pixels with nibble 1 and palettes with bright PS1 BGR555 gold.
    std::memset(buf.data() + kSec, 0x11, static_cast<std::size_t>(kFontSecs + kFrameSecs) * kSec);
    const std::size_t clut_off = static_cast<std::size_t>(1U + kFontSecs + kFrameSecs) * kSec;
    for (std::size_t i = 0U; i < 256U; ++i)
    {
        core::WriteInt<std::uint16_t, false>(buf.data() + clut_off + (i * 2U), 0x7FFFU);
        core::WriteInt<std::uint16_t, false>(buf.data() + clut_off + kSec + (i * 2U), 0x421FU);
    }
    return buf;
}

void TestEmiSkinBaker()
{
    const std::vector<std::uint8_t> emi = MakeSyntheticFirstEmi();
    std::vector<bof3::EmiTocEntry> entries;
    CHECK(bof3::ParseEmiToc(emi, entries));
    CHECK(entries.size() == 4U);
    engine::BakedUiSkin skin;
    CHECK(bof3::BakeFirstEmiSkin(emi, skin));
    CHECK(skin.Valid());
    CHECK(skin.panel_tile.Valid());
    CHECK(skin.cursor.Valid());
    CHECK(skin.ps_buttons[0].Valid());
    CHECK(skin.source_hash != 0U);
    // Corrupt tag must fail cleanly.
    std::vector<std::uint8_t> bad = emi;
    bad[8] = 'X';
    engine::BakedUiSkin bad_skin;
    CHECK(!bof3::BakeFirstEmiSkin(bad, bad_skin));
    if (const char* disc_env = std::getenv("BOF3_DISC"); disc_env != nullptr && disc_env[0] != '\0')
    {
        auto disc = psx::OpenCueImage(disc_env);
        CHECK(disc != nullptr);
        if (disc != nullptr)
        {
            engine::BakedUiSkin real_skin;
            CHECK(bof3::Bof3UiSkinProvider().Bake(*disc, real_skin));
            CHECK(real_skin.Valid());
            // Frame border pixels (top bevel row y=3, x=6) must be non-empty opaque pixels.
            const std::size_t border_px =
                ((3U * static_cast<std::size_t>(real_skin.width)) + 6U) * 4U;
            CHECK(real_skin.rgba[border_px + 3U] == 255U);
            // Frame center (y=12, x=14) must remain transparent so panel_tile shows through.
            const std::size_t center_px =
                ((12U * static_cast<std::size_t>(real_skin.width)) + 14U) * 4U;
            CHECK(real_skin.rgba[center_px + 3U] == 0U);
        }
    }
}

void TestWidescreenHostHooks()
{
    psx::SetWidescreenHostExtraCols(0);
    CHECK(Port_WidescreenExtraCols() == 0);
    CHECK(Port_WidescreenRingInset(3) == 3);
    CHECK(Port_WidescreenCellCullX(-50) == 0 && Port_WidescreenCellCullX(-51) == 1);
    CHECK(Port_WidescreenCellCullX(370) == 0 && Port_WidescreenCellCullX(371) == 1);

    psx::SetWidescreenHostExtraCols(54);
    CHECK(Port_WidescreenExtraCols() == 54);
    CHECK(Port_WidescreenRingInset(3) == 1 && Port_WidescreenRingInset(1) == 0);
    CHECK(Port_WidescreenCellCullX(-104) == 0 && Port_WidescreenCellCullX(-105) == 1);
    CHECK(Port_WidescreenCellCullX(424) == 0 && Port_WidescreenCellCullX(425) == 1);

    psx::SetWidescreenHostExtraCols(120);
    CHECK(Port_WidescreenRingInset(3) == 0);
    CHECK(Port_WidescreenCellCullX(-170) == 0 && Port_WidescreenCellCullX(490) == 0);
    CHECK(Port_WidescreenCellCullX(491) == 1);

    psx::SetWidescreenHostExtraCols(0);
    CHECK(Port_WidescreenExtraCols() == 0);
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
    bof3::test::TestWidescreenHostHooks();
    bof3::test::TestEmiSkinBaker();
    if (bof3::test::g_failures != 0)
    {
        return 1;
    }
    std::printf("game tests: all passed\n");
    return 0;
}
