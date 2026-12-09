#include "engine/ui/skin_atlas.h"

#include "core/endian.h"
#include "core/fs.h"
#include "core/log.h"
#include "engine/ui/backend.h"
#include "engine/ui/theme.h"
#include "machine/ui_skin.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::ui
{
namespace
{
constexpr std::uint32_t kCacheMagic = 0x4B533342U; // "B3SK"
constexpr std::uint32_t kCacheVersion = 2U;
constexpr std::size_t kRgbaBytes = 4U;

void AppendU32(std::vector<std::uint8_t>& buf, std::uint32_t v)
{
    const std::size_t off = buf.size();
    buf.resize(off + sizeof(std::uint32_t));
    core::WriteInt<std::uint32_t, false>(buf.data() + off, v);
}

void AppendU64(std::vector<std::uint8_t>& buf, std::uint64_t v)
{
    const std::size_t off = buf.size();
    buf.resize(off + sizeof(std::uint64_t));
    core::WriteInt<std::uint64_t, false>(buf.data() + off, v);
}

void AppendF32(std::vector<std::uint8_t>& buf, float v)
{
    AppendU32(buf, std::bit_cast<std::uint32_t>(v));
}

void AppendUvRect(std::vector<std::uint8_t>& buf, const SkinUvRect& r)
{
    AppendF32(buf, r.u0);
    AppendF32(buf, r.v0);
    AppendF32(buf, r.u1);
    AppendF32(buf, r.v1);
    AppendU32(buf, static_cast<std::uint32_t>(r.width));
    AppendU32(buf, static_cast<std::uint32_t>(r.height));
}

void AppendNineSlice(std::vector<std::uint8_t>& buf, const SkinNineSlice& ns)
{
    AppendF32(buf, ns.u0);
    AppendF32(buf, ns.v0);
    AppendF32(buf, ns.u1);
    AppendF32(buf, ns.v1);
    AppendF32(buf, ns.inner_u0);
    AppendF32(buf, ns.inner_v0);
    AppendF32(buf, ns.inner_u1);
    AppendF32(buf, ns.inner_v1);
    AppendF32(buf, ns.border_l);
    AppendF32(buf, ns.border_t);
    AppendF32(buf, ns.border_r);
    AppendF32(buf, ns.border_b);
}

struct Reader
{
    std::span<const std::uint8_t> data;
    std::size_t pos = 0U;

    bool ReadU32(std::uint32_t& out) noexcept
    {
        if (pos + sizeof(std::uint32_t) > data.size())
        {
            return false;
        }
        out = core::ReadLe32(data.data() + pos);
        pos += sizeof(std::uint32_t);
        return true;
    }

    bool ReadU64(std::uint64_t& out) noexcept
    {
        if (pos + sizeof(std::uint64_t) > data.size())
        {
            return false;
        }
        out = core::ReadLe64(data.data() + pos);
        pos += sizeof(std::uint64_t);
        return true;
    }

    bool ReadF32(float& out) noexcept
    {
        std::uint32_t bits = 0U;
        if (!ReadU32(bits))
        {
            return false;
        }
        out = std::bit_cast<float>(bits);
        return true;
    }

    bool ReadUvRect(SkinUvRect& r) noexcept
    {
        std::uint32_t w = 0U;
        std::uint32_t h = 0U;
        const bool ok = ReadF32(r.u0) && ReadF32(r.v0) && ReadF32(r.u1) && ReadF32(r.v1) &&
                        ReadU32(w) && ReadU32(h);
        r.width = static_cast<int>(w);
        r.height = static_cast<int>(h);
        return ok;
    }

    bool ReadNineSlice(SkinNineSlice& ns) noexcept
    {
        return ReadF32(ns.u0) && ReadF32(ns.v0) && ReadF32(ns.u1) && ReadF32(ns.v1) &&
               ReadF32(ns.inner_u0) && ReadF32(ns.inner_v0) && ReadF32(ns.inner_u1) &&
               ReadF32(ns.inner_v1) && ReadF32(ns.border_l) && ReadF32(ns.border_t) &&
               ReadF32(ns.border_r) && ReadF32(ns.border_b);
    }
};

} // namespace

std::filesystem::path SkinCachePath(const std::filesystem::path& cache_dir,
                                    std::uint64_t source_hash)
{
    return cache_dir / std::format("ui-atlas-{:016x}.raw", source_hash);
}

bool SaveSkinCache(const std::filesystem::path& path, const BakedUiSkin& skin)
{
    if (!skin.Valid())
    {
        return false;
    }
    constexpr std::size_t kCacheHeaderReserve = 4096U;
    std::vector<std::uint8_t> buf;
    buf.reserve(skin.rgba.size() + kCacheHeaderReserve);
    AppendU32(buf, kCacheMagic);
    AppendU32(buf, kCacheVersion);
    AppendU64(buf, skin.source_hash);
    AppendU32(buf, static_cast<std::uint32_t>(skin.width));
    AppendU32(buf, static_cast<std::uint32_t>(skin.height));
    AppendUvRect(buf, skin.panel_tile);
    AppendNineSlice(buf, skin.frame);
    AppendUvRect(buf, skin.cursor);
    for (const SkinUvRect& b : skin.ps_buttons)
    {
        AppendUvRect(buf, b);
    }
    for (const SkinUvRect& g : skin.font_ascii)
    {
        AppendUvRect(buf, g);
    }
    buf.insert(buf.end(), skin.rgba.begin(), skin.rgba.end());
    return core::WriteFileAtomic(path, buf);
}

bool LoadSkinCache(const std::filesystem::path& path, std::uint64_t expected_hash, BakedUiSkin& out)
{
    const auto bytes = core::ReadFileBytes(path);
    if (!bytes)
    {
        return false;
    }
    Reader rd{.data = *bytes};
    std::uint32_t magic = 0U;
    std::uint32_t version = 0U;
    std::uint64_t hash = 0U;
    std::uint32_t w = 0U;
    std::uint32_t h = 0U;
    if (!rd.ReadU32(magic) || !rd.ReadU32(version) || !rd.ReadU64(hash) || !rd.ReadU32(w) ||
        !rd.ReadU32(h) || magic != kCacheMagic || version != kCacheVersion ||
        (expected_hash != 0U && hash != expected_hash))
    {
        return false;
    }
    BakedUiSkin tmp;
    tmp.width = static_cast<int>(w);
    tmp.height = static_cast<int>(h);
    tmp.source_hash = hash;
    bool ok =
        rd.ReadUvRect(tmp.panel_tile) && rd.ReadNineSlice(tmp.frame) && rd.ReadUvRect(tmp.cursor);
    for (SkinUvRect& b : tmp.ps_buttons)
    {
        ok = ok && rd.ReadUvRect(b);
    }
    for (SkinUvRect& g : tmp.font_ascii)
    {
        ok = ok && rd.ReadUvRect(g);
    }
    const std::size_t pixel_bytes =
        static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * kRgbaBytes;
    if (!ok || rd.pos + pixel_bytes != bytes->size())
    {
        return false;
    }
    tmp.rgba.assign(bytes->begin() + static_cast<std::ptrdiff_t>(rd.pos), bytes->end());
    if (!tmp.Valid())
    {
        return false;
    }
    out = std::move(tmp);
    return true;
}

bool SkinAtlas::LoadFromBaked(IBackend* backend, const BakedUiSkin& baked)
{
    Release(backend);
    m_attempted = true;
    if (backend == nullptr || !baked.Valid())
    {
        return false;
    }
    m_texture = backend->CreateTextureRgba8(baked.width, baked.height, baked.rgba);
    if (m_texture == kInvalidTexture)
    {
        return false;
    }
    m_atlas_bytes = baked.rgba.size();
    m_frame = baked.frame;
    m_panel_tile = baked.panel_tile;
    m_cursor = baked.cursor;
    m_ps_buttons = baked.ps_buttons;
    m_font_ascii = baked.font_ascii;
    return true;
}

bool SkinAtlas::EnsureLoaded(IBackend* backend, psx::IDiscSource* disc,
                             const IUiSkinProvider* provider,
                             const std::filesystem::path& cache_dir)
{
    if (m_texture != kInvalidTexture)
    {
        return true;
    }
    if (m_attempted || backend == nullptr || disc == nullptr || provider == nullptr)
    {
        return false;
    }
    m_attempted = true;
    const std::optional<std::uint64_t> hash = provider->SourceHash(*disc);
    if (!hash)
    {
        return false;
    }
    BakedUiSkin baked;
    const std::filesystem::path cache_file =
        !cache_dir.empty() ? SkinCachePath(cache_dir, *hash) : std::filesystem::path{};
    if (!cache_file.empty() && LoadSkinCache(cache_file, *hash, baked))
    {
        core::Log::Info("ui", "loaded cached UI skin atlas ({}x{})", baked.width, baked.height);
        return LoadFromBaked(backend, baked);
    }
    if (!provider->Bake(*disc, baked))
    {
        core::Log::Warn("ui", "UI skin bake failed; falling back to neutral theme");
        return false;
    }
    if (!cache_file.empty())
    {
        (void)SaveSkinCache(cache_file, baked);
    }
    core::Log::Info("ui", "baked UI skin atlas from disc ({}x{})", baked.width, baked.height);
    return LoadFromBaked(backend, baked);
}

void SkinAtlas::Release(IBackend* backend)
{
    if (backend != nullptr && m_texture != kInvalidTexture)
    {
        backend->DestroyTexture(m_texture);
    }
    m_texture = kInvalidTexture;
    m_atlas_bytes = 0U;
    m_attempted = false;
    m_frame = {};
    m_panel_tile = {};
    m_cursor = {};
    m_ps_buttons = {};
    m_font_ascii = {};
}

} // namespace engine::ui

namespace engine::theme
{

UiTheme MakeGameTheme(const ui::SkinAtlas* skin) noexcept
{
    if (skin == nullptr || !skin->Loaded())
    {
        return MakeNeutralTheme();
    }
    UiTheme t;
    t.game_skin = true;
    t.backdrop = kGameBackdrop;
    t.rail = kGameRail;
    t.card = kGameCard;
    t.card_active = kGameCardActive;
    t.border = kGameBorder;
    t.accent = kGameAccent;
    t.accent_tint = kGameAccentTint;
    t.text_primary = kGameTextPrimary;
    t.text_secondary = kGameTextSecondary;
    t.text_muted = kGameTextMuted;
    t.danger = kDanger;
    t.skin_tex = skin->Texture();
    const SkinNineSlice& f = skin->Frame();
    t.frame = ui::NineSlice{
        .uv_min = {f.u0, f.v0},
        .uv_max = {f.u1, f.v1},
        .uv_inner_min = {f.inner_u0, f.inner_v0},
        .uv_inner_max = {f.inner_u1, f.inner_v1},
        .border_l = f.border_l,
        .border_t = f.border_t,
        .border_r = f.border_r,
        .border_b = f.border_b,
    };
    t.panel_tile = skin->PanelTile();
    t.cursor = skin->Cursor();
    t.ps_buttons = skin->PsButtons();
    return t;
}

} // namespace engine::theme
