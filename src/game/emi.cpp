#include "game/emi.h"

#include "psx/address_space.h"
#include "psx/disc.h"

#include "core/endian.h"
#include "core/hash.h"
#include "core/log.h"
#include "machine/images.h"
#include "machine/overlay_registry.h"
#include "machine/ui_skin.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace
{
constexpr std::uint32_t kEmiSectorBytes = 0x800U;
constexpr std::uint32_t kEmiSectorRoundMask = 0x7FFU;
constexpr std::size_t kEmiTagOffset = 8U;
constexpr std::size_t kEmiTocEntryBytes = 16U;
constexpr std::size_t kEmiOffLoadArg = 4U;
constexpr std::size_t kEmiOffFirstWord = 8U;
constexpr std::size_t kEmiOffType = 12U;
constexpr std::uint16_t kEmiTypeRam = 0U;
constexpr std::uint16_t kEmiTypeVram = 3U;
constexpr std::string_view kEmiTag = "MATH_TBL";
constexpr std::string_view kFirstEmiPath = "BIN/ETC/FIRST.EMI";

constexpr std::uint32_t kFontTpageLoadArg = 0x1E000200U;
constexpr std::uint32_t kFrameTpageLoadArg = 0x1C080200U;
constexpr std::uint32_t kClutRow480LoadArg = 0x80033800U;
constexpr std::uint32_t kClutRow481LoadArg = 0x80033A00U;
constexpr std::uint32_t kClutRowBytes = 512U;
constexpr std::size_t kClutColorsPerRow = 256U;
constexpr std::size_t kClutPaletteStride = 16U;
constexpr std::size_t kVramTileDim = 32U;
constexpr std::size_t kRgbaBytes = 4U;
constexpr int kSkinAtlasW = 512;
constexpr int kSkinAtlasH = 256;

struct VramPage4bpp
{
    int width_px = 0;
    int height_px = 0;
    std::vector<std::uint8_t> bytes;
};

struct RgbaColor
{
    std::uint8_t r = 0U;
    std::uint8_t g = 0U;
    std::uint8_t b = 0U;
    std::uint8_t a = 0U;
};

RgbaColor DecodePs1Color(std::uint16_t c) noexcept
{
    if (c == 0U)
    {
        return {};
    }
    constexpr std::uint16_t kMask5 = 0x1FU;
    constexpr unsigned kShiftG = 5U;
    constexpr unsigned kShiftB = 10U;
    constexpr unsigned kShiftUp = 3U;
    constexpr unsigned kShiftDown = 2U;
    constexpr std::uint8_t kOpaque = 255U;
    const auto expand = [](std::uint16_t v) noexcept -> std::uint8_t
    { return static_cast<std::uint8_t>((v << kShiftUp) | (v >> kShiftDown)); };
    return {
        expand(c & kMask5),
        expand((c >> kShiftG) & kMask5),
        expand((c >> kShiftB) & kMask5),
        kOpaque,
    };
}

bool UnpackVramEntry(std::span<const std::uint8_t> archive, const bof3::EmiTocEntry& entry,
                     VramPage4bpp& out)
{
    constexpr unsigned kColsShift = 8U;
    constexpr std::uint32_t kColsMask = 0x3FU;
    const auto cols = static_cast<std::size_t>((entry.load_arg >> kColsShift) & kColsMask);
    const std::size_t sectors = (static_cast<std::size_t>(entry.size) + kEmiSectorRoundMask) /
                                static_cast<std::size_t>(kEmiSectorBytes);
    if (cols == 0U || sectors == 0U || (sectors % cols) != 0U)
    {
        return false;
    }
    const std::size_t rows = sectors / cols;
    const std::size_t row_bytes = cols * kVramTileDim * 2U;
    out.width_px = static_cast<int>(row_bytes * 2U);
    out.height_px = static_cast<int>(rows * kVramTileDim);
    out.bytes.assign(row_bytes * static_cast<std::size_t>(out.height_px), 0U);
    constexpr std::size_t kTileRowBytes = kVramTileDim * 2U;
    for (std::size_t s = 0U; s < sectors; ++s)
    {
        const std::size_t src_off =
            static_cast<std::size_t>(entry.data_offset) + (s * kEmiSectorBytes);
        if (src_off + kEmiSectorBytes > archive.size())
        {
            return false;
        }
        const std::size_t tile_col = s % cols;
        const std::size_t tile_row = s / cols;
        for (std::size_t y = 0U; y < kVramTileDim; ++y)
        {
            const std::size_t dst_off =
                (((tile_row * kVramTileDim) + y) * row_bytes) + (tile_col * kTileRowBytes);
            std::memcpy(out.bytes.data() + dst_off, archive.data() + src_off + (y * kTileRowBytes),
                        kTileRowBytes);
        }
    }
    return true;
}

bool ReadClutRow(std::span<const std::uint8_t> archive, const bof3::EmiTocEntry& entry,
                 std::array<std::uint16_t, kClutColorsPerRow>& out)
{
    if (entry.size < kClutRowBytes ||
        static_cast<std::size_t>(entry.data_offset) + kClutRowBytes > archive.size())
    {
        return false;
    }
    const std::uint8_t* p = archive.data() + entry.data_offset;
    for (std::size_t i = 0U; i < kClutColorsPerRow; ++i)
    {
        out[i] = core::ReadLe16(p + (i * 2U));
    }
    return true;
}

void Blit4bppRegion(const VramPage4bpp& page, int src_x, int src_y, int w, int h,
                    const std::array<std::uint16_t, kClutColorsPerRow>& clut_row, int palette_idx,
                    std::vector<std::uint8_t>& atlas, int dst_x, int dst_y)
{
    constexpr std::uint8_t kNibbleMask = 0x0FU;
    constexpr unsigned kNibbleShift = 4U;
    const std::size_t page_stride = static_cast<std::size_t>(page.width_px) / 2U;
    const std::size_t pal_base = static_cast<std::size_t>(palette_idx) * kClutPaletteStride;
    for (int y = 0; y < h; ++y)
    {
        const int py = src_y + y;
        if (py < 0 || py >= page.height_px)
        {
            continue;
        }
        for (int x = 0; x < w; ++x)
        {
            const int px = src_x + x;
            if (px < 0 || px >= page.width_px)
            {
                continue;
            }
            const std::uint8_t byte = page.bytes[(static_cast<std::size_t>(py) * page_stride) +
                                                 (static_cast<std::size_t>(px) / 2U)];
            const auto idx = static_cast<std::uint8_t>(
                (byte >> ((static_cast<unsigned>(px) & 1U) * kNibbleShift)) & kNibbleMask);
            const RgbaColor col = DecodePs1Color(clut_row[pal_base + idx]);
            const std::size_t off =
                ((static_cast<std::size_t>(dst_y + y) * static_cast<std::size_t>(kSkinAtlasW)) +
                 static_cast<std::size_t>(dst_x + x)) *
                kRgbaBytes;
            atlas[off + 0U] = col.r;
            atlas[off + 1U] = col.g;
            atlas[off + 2U] = col.b;
            constexpr std::size_t kAlphaOff = 3U;
            atlas[off + kAlphaOff] = col.a;
        }
    }
}

void CopyAtlasPixel(std::vector<std::uint8_t>& atlas, int sx, int sy, int dx, int dy)
{
    const std::size_t src =
        ((static_cast<std::size_t>(sy) * static_cast<std::size_t>(kSkinAtlasW)) +
         static_cast<std::size_t>(sx)) *
        kRgbaBytes;
    const std::size_t dst =
        ((static_cast<std::size_t>(dy) * static_cast<std::size_t>(kSkinAtlasW)) +
         static_cast<std::size_t>(dx)) *
        kRgbaBytes;
    std::memcpy(atlas.data() + dst, atlas.data() + src, kRgbaBytes);
}

void ExtrudeBorder1px(std::vector<std::uint8_t>& atlas, int x, int y, int w, int h)
{
    for (int i = 0; i < w; ++i)
    {
        CopyAtlasPixel(atlas, x + i, y, x + i, y - 1);
        CopyAtlasPixel(atlas, x + i, y + h - 1, x + i, y + h);
    }
    for (int j = -1; j <= h; ++j)
    {
        CopyAtlasPixel(atlas, x, y + j, x - 1, y + j);
        CopyAtlasPixel(atlas, x + w - 1, y + j, x + w, y + j);
    }
}

machine::SkinUvRect MakeUvRect(int x, int y, int w, int h) noexcept
{
    const float inv_w = 1.0F / static_cast<float>(kSkinAtlasW);
    const float inv_h = 1.0F / static_cast<float>(kSkinAtlasH);
    return {
        .u0 = static_cast<float>(x) * inv_w,
        .v0 = static_cast<float>(y) * inv_h,
        .u1 = static_cast<float>(x + w) * inv_w,
        .v1 = static_cast<float>(y + h) * inv_h,
        .width = w,
        .height = h,
    };
}

void BakeOrnateNineSlice(const VramPage4bpp& frame_page,
                         const std::array<std::uint16_t, kClutColorsPerRow>& clut481,
                         machine::BakedUiSkin& out)
{
    // g_UISpriteRects896[40..47] on FIRST.EMI entry #5 (896,256) packs a 24x21 bevelled
    // stone-and-gold window frame with transparent interior at (0, 192) using clut(176, 481).
    constexpr int kFramePal = 11;
    constexpr int kSrcX = 0;
    constexpr int kSrcY = 192;
    constexpr int kFrameW = 24;
    constexpr int kFrameH = 21;
    constexpr int kCorner = 6;
    constexpr int kDstX = 3;
    constexpr int kDstY = 3;
    Blit4bppRegion(frame_page, kSrcX, kSrcY, kFrameW, kFrameH, clut481, kFramePal, out.rgba, kDstX,
                   kDstY);
    ExtrudeBorder1px(out.rgba, kDstX, kDstY, kFrameW, kFrameH);
    const float inv_w = 1.0F / static_cast<float>(kSkinAtlasW);
    const float inv_h = 1.0F / static_cast<float>(kSkinAtlasH);
    out.frame = machine::SkinNineSlice{
        .u0 = static_cast<float>(kDstX) * inv_w,
        .v0 = static_cast<float>(kDstY) * inv_h,
        .u1 = static_cast<float>(kDstX + kFrameW) * inv_w,
        .v1 = static_cast<float>(kDstY + kFrameH) * inv_h,
        .inner_u0 = static_cast<float>(kDstX + kCorner) * inv_w,
        .inner_v0 = static_cast<float>(kDstY + kCorner) * inv_h,
        .inner_u1 = static_cast<float>(kDstX + kFrameW - kCorner) * inv_w,
        .inner_v1 = static_cast<float>(kDstY + kFrameH - kCorner) * inv_h,
        .border_l = static_cast<float>(kCorner),
        .border_t = static_cast<float>(kCorner),
        .border_r = static_cast<float>(kCorner),
        .border_b = static_cast<float>(kCorner),
    };
}

void BakeFontGlyphs(const VramPage4bpp& font_page,
                    const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
                    machine::BakedUiSkin& out)
{
    constexpr int kMsgCols = 31;
    constexpr int kGlyphW = 8;
    constexpr int kGlyphH = 12;
    constexpr int kMsgBaseY = 72;
    constexpr int kPsFirstCode = 0x80;
    constexpr int kPsDstX = 104;
    constexpr int kPsDstY = 4;
    constexpr int kPsStepX = 12;
    constexpr std::array<int, machine::kSkinPsButtonCount> kPsPals = {2, 1, 6, 5};
    for (std::size_t i = 0U; i < machine::kSkinPsButtonCount; ++i)
    {
        const int rel = (kPsFirstCode + static_cast<int>(i)) - static_cast<int>('0');
        const int su = (rel % kMsgCols) * kGlyphW;
        const int sv = ((rel / kMsgCols) * kGlyphH) + kMsgBaseY;
        const int dx = kPsDstX + (static_cast<int>(i) * kPsStepX);
        Blit4bppRegion(font_page, su, sv, kGlyphW, kGlyphH, clut480, kPsPals[i], out.rgba, dx,
                       kPsDstY);
        out.ps_buttons[i] = MakeUvRect(dx, kPsDstY, kGlyphW, kGlyphH);
    }

    constexpr int kAsciiDstY = 64;
    constexpr int kAsciiStepX = 10;
    constexpr int kAsciiStepY = 14;
    constexpr int kAsciiCols = 32;
    for (auto c = static_cast<std::size_t>('0'); c <= static_cast<std::size_t>('z'); ++c)
    {
        const int rel = static_cast<int>(c) - static_cast<int>('0');
        const int su = (rel % kMsgCols) * kGlyphW;
        const int sv = ((rel / kMsgCols) * kGlyphH) + kMsgBaseY;
        const std::size_t slot = c - machine::kSkinAsciiStart;
        const int dx = 4 + (static_cast<int>(slot % kAsciiCols) * kAsciiStepX);
        const int dy = kAsciiDstY + (static_cast<int>(slot / kAsciiCols) * kAsciiStepY);
        Blit4bppRegion(font_page, su, sv, kGlyphW, kGlyphH, clut480, 0, out.rgba, dx, dy);
        out.font_ascii[slot] = MakeUvRect(dx, dy, kGlyphW, kGlyphH);
    }
}

void BakeFontAndSprites(const VramPage4bpp& font_page,
                        const std::array<std::uint16_t, kClutColorsPerRow>& clut480,
                        const std::array<std::uint16_t, kClutColorsPerRow>& clut481,
                        machine::BakedUiSkin& out)
{
    constexpr int kTileSrcY = 240;
    constexpr int kTileDim = 16;
    constexpr int kTileDstX = 49;
    constexpr int kTileDstY = 3;
    Blit4bppRegion(font_page, 0, kTileSrcY, kTileDim, kTileDim, clut481, 0, out.rgba, kTileDstX,
                   kTileDstY);
    ExtrudeBorder1px(out.rgba, kTileDstX, kTileDstY, kTileDim, kTileDim);
    out.panel_tile = MakeUvRect(kTileDstX, kTileDstY, kTileDim, kTileDim);

    constexpr int kCursorSrcX = 204;
    constexpr int kCursorSrcY = 156;
    constexpr int kCursorW = 24;
    constexpr int kCursorH = 12;
    constexpr int kCursorDstX = 72;
    constexpr int kCursorDstY = 4;
    Blit4bppRegion(font_page, kCursorSrcX, kCursorSrcY, kCursorW, kCursorH, clut480, 2, out.rgba,
                   kCursorDstX, kCursorDstY);
    out.cursor = MakeUvRect(kCursorDstX, kCursorDstY, kCursorW, kCursorH);
    BakeFontGlyphs(font_page, clut480, out);
}

class CBof3UiSkinProvider final : public machine::IUiSkinProvider
{
public:
    [[nodiscard]] std::optional<std::uint64_t> SourceHash(psx::IDiscSource& disc) const override
    {
        const auto bytes = disc.ReadFile(kFirstEmiPath);
        if (!bytes || bytes->empty())
        {
            return std::nullopt;
        }
        return core::Fnv1a64(*bytes);
    }

    [[nodiscard]] bool Bake(psx::IDiscSource& disc, machine::BakedUiSkin& out) const override
    {
        const auto bytes = disc.ReadFile(kFirstEmiPath);
        if (!bytes || bytes->empty())
        {
            return false;
        }
        return bof3::BakeFirstEmiSkin(*bytes, out);
    }
};

bof3::EmiLoader* s_active_loader = nullptr;

bof3::EmiLoader& DefaultLoader()
{
    static bof3::EmiLoader s_default;
    return s_default;
}

bool TransferCoversCode(const machine::ProgramImage& image, std::uint32_t destination,
                        std::uint32_t size)
{
    if (!image.HasCodeRange())
    {
        return true;
    }
    const std::uint64_t end = static_cast<std::uint64_t>(destination) + size;
    return destination <= image.code_begin && static_cast<std::uint64_t>(image.code_end) <= end;
}

} // namespace

// NOLINTBEGIN(readability-identifier-naming)
extern "C" int Port_ActivateOverlay(std::uint32_t load_arg, std::uint32_t first_word,
                                    std::uint32_t bytes_left)
{
    if (bof3::EmiLoader* loader = bof3::EmiLoader::Active())
    {
        return loader->OnLoadEntry(load_arg, first_word, bytes_left);
    }
    return 0;
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{

EmiLoader* EmiLoader::Active() noexcept
{
    return s_active_loader;
}

EmiLoader* EmiLoader::SetActive(EmiLoader* loader) noexcept
{
    EmiLoader* prev = s_active_loader;
    s_active_loader = loader;
    return prev;
}

void EmiLoader::ForgetClamped(std::uint32_t destination, std::uint32_t size) const
{
    constexpr std::uint64_t kRamEnd = static_cast<std::uint64_t>(psx::kRamBase) + psx::kRamSize;
    if (destination < psx::kRamBase || destination >= kRamEnd || size == 0 || m_registry == nullptr)
    {
        return;
    }
    const std::uint64_t end =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(destination) + size, kRamEnd);
    m_registry->ForgetOverlapping(destination, static_cast<std::uint32_t>(end));
}

int EmiLoader::OnLoadEntry(std::uint32_t load_arg, std::uint32_t first_word,
                           std::uint32_t bytes_left)
{
    if (m_registry == nullptr || m_bindings.step == nullptr)
    {
        return 0;
    }
    if (*m_bindings.step == 0U)
    {
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        ForgetClamped(load_arg, bytes_left);
        if (const machine::ProgramImage* candidate = m_registry->Find(load_arg, first_word))
        {
            if (TransferCoversCode(*candidate, load_arg, bytes_left))
            {
                m_entry_image = candidate;
                m_registry->SetPendingTransferImage(m_registry->ImageIndex(*candidate));
            }
            else
            {
                core::Log::Warn("game",
                                "skipping overlay \"{}\" at 0x{:08X}: transfer size 0x{:X} does "
                                "not cover code [0x{:08X}, 0x{:08X})",
                                candidate->name, load_arg, bytes_left, candidate->code_begin,
                                candidate->code_end);
            }
        }
    }

    if (m_entry_image == nullptr)
    {
        return 0;
    }

    if (bytes_left <= kEmiSectorBytes)
    {
        m_registry->Activate(*m_entry_image);
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        m_registry->NotifyChanged();
    }
    return 0;
}

bool EmiLoader::Install(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                        const EmiLoaderBindings& bindings)
{
    disc.BindSlotLbas({bindings.slot_lbas, bindings.slot_count});

    m_registry = &registry;
    m_bindings = bindings;
    const machine::ProgramImage* exe = registry.Named(bindings.exe_image_name);
    if (exe == nullptr)
    {
        core::Log::Error("game",
                         "the image table has no \"{}\"; this is not the supported disc version",
                         bindings.exe_image_name);
        return false;
    }

    SetActive(this);
    registry.Activate(*exe);
    registry.SetAfterRestore(&ResetEmiPending);
    registry.NotifyChanged();
    return true;
}

void EmiLoader::ResetPending()
{
    m_entry_image = nullptr;
    if (m_registry != nullptr)
    {
        m_registry->SetPendingTransferImage(std::nullopt);
    }
}

bool InstallEmiLoader(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                      const EmiLoaderBindings& bindings)
{
    return DefaultLoader().Install(registry, disc, bindings);
}

void ResetEmiPending()
{
    if (EmiLoader* loader = EmiLoader::Active())
    {
        loader->ResetPending();
    }
}

bool ParseEmiToc(std::span<const std::uint8_t> archive, std::vector<EmiTocEntry>& out_entries)
{
    out_entries.clear();
    if (archive.size() < kEmiSectorBytes)
    {
        return false;
    }
    const std::string_view tag(reinterpret_cast<const char*>(archive.data() + kEmiTagOffset),
                               kEmiTag.size());
    if (tag != kEmiTag)
    {
        return false;
    }
    const std::uint32_t count = core::ReadLe32(archive.data());
    constexpr std::uint32_t kMaxEntries = (kEmiSectorBytes / kEmiTocEntryBytes) - 1U;
    if (count == 0U || count > kMaxEntries)
    {
        return false;
    }
    out_entries.reserve(count);
    std::uint32_t sector = 1U;
    for (std::uint32_t i = 1U; i <= count; ++i)
    {
        const std::uint8_t* row =
            archive.data() + (static_cast<std::size_t>(i) * kEmiTocEntryBytes);
        EmiTocEntry e{};
        e.size = core::ReadLe32(row);
        e.load_arg = core::ReadLe32(row + kEmiOffLoadArg);
        e.first_word = core::ReadLe32(row + kEmiOffFirstWord);
        e.type = core::ReadLe16(row + kEmiOffType);
        e.data_offset = sector * kEmiSectorBytes;
        const std::uint32_t nsecs = (e.size + kEmiSectorRoundMask) / kEmiSectorBytes;
        if (static_cast<std::size_t>(e.data_offset) + e.size > archive.size())
        {
            out_entries.clear();
            return false;
        }
        out_entries.push_back(e);
        sector += nsecs;
    }
    return true;
}

const EmiTocEntry* FindTocEntry(std::span<const EmiTocEntry> entries, std::uint16_t type,
                                std::uint32_t load_arg)
{
    for (const EmiTocEntry& e : entries)
    {
        if (e.type == type && e.load_arg == load_arg)
        {
            return &e;
        }
    }
    return nullptr;
}

bool BakeFirstEmiSkin(std::span<const std::uint8_t> first_emi, machine::BakedUiSkin& out)
{
    std::vector<EmiTocEntry> entries;
    if (!ParseEmiToc(first_emi, entries))
    {
        return false;
    }
    const EmiTocEntry* font_e = FindTocEntry(entries, kEmiTypeVram, kFontTpageLoadArg);
    const EmiTocEntry* frame_e = FindTocEntry(entries, kEmiTypeVram, kFrameTpageLoadArg);
    const EmiTocEntry* clut480_e = FindTocEntry(entries, kEmiTypeRam, kClutRow480LoadArg);
    const EmiTocEntry* clut481_e = FindTocEntry(entries, kEmiTypeRam, kClutRow481LoadArg);
    VramPage4bpp font_page;
    VramPage4bpp frame_page;
    std::array<std::uint16_t, kClutColorsPerRow> clut480{};
    std::array<std::uint16_t, kClutColorsPerRow> clut481{};
    if (font_e == nullptr || frame_e == nullptr || clut480_e == nullptr || clut481_e == nullptr ||
        !UnpackVramEntry(first_emi, *font_e, font_page) ||
        !UnpackVramEntry(first_emi, *frame_e, frame_page) ||
        !ReadClutRow(first_emi, *clut480_e, clut480) ||
        !ReadClutRow(first_emi, *clut481_e, clut481))
    {
        return false;
    }
    out = {};
    out.width = kSkinAtlasW;
    out.height = kSkinAtlasH;
    out.source_hash = core::Fnv1a64(first_emi);
    out.rgba.assign(static_cast<std::size_t>(kSkinAtlasW) * static_cast<std::size_t>(kSkinAtlasH) *
                        kRgbaBytes,
                    0U);
    BakeOrnateNineSlice(frame_page, clut481, out);
    BakeFontAndSprites(font_page, clut480, clut481, out);
    return out.Valid();
}

const machine::IUiSkinProvider& Bof3UiSkinProvider()
{
    static const CBof3UiSkinProvider s_provider;
    return s_provider;
}

} // namespace bof3
