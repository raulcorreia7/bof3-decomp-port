#include "engine/ui/skin_atlas.h"

#include "core/endian.h"
#include "core/fs.h"
#include "core/log.h"
#include "core/math.h"
#include "engine/ui/backend.h"
#include "engine/ui/theme.h"
#include "machine/ui_skin.h"
#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_init.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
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
constexpr std::uint32_t kCacheMagic = 0x4B533342U;
constexpr std::uint32_t kCacheVersion = 4U;
constexpr std::size_t kRgbaBytes = 4U;
constexpr std::uint32_t kMaxSfxSamplesPerClip = 262144U;
constexpr int kSfxChannels = 2;

template <typename T> void AppendLe(std::vector<std::uint8_t>& buf, T v)
{
    const std::size_t off = buf.size();
    buf.resize(off + sizeof(T));
    core::WriteInt<T, false>(buf.data() + off, v);
}

void AppendU32(std::vector<std::uint8_t>& buf, std::uint32_t v)
{
    AppendLe(buf, v);
}

void AppendU64(std::vector<std::uint8_t>& buf, std::uint64_t v)
{
    AppendLe(buf, v);
}

void AppendF32(std::vector<std::uint8_t>& buf, float v)
{
    AppendU32(buf, std::bit_cast<std::uint32_t>(v));
}

void AppendUvRect(std::vector<std::uint8_t>& buf, const machine::SkinUvRect& r)
{
    AppendF32(buf, r.u0);
    AppendF32(buf, r.v0);
    AppendF32(buf, r.u1);
    AppendF32(buf, r.v1);
    AppendU32(buf, static_cast<std::uint32_t>(r.width));
    AppendU32(buf, static_cast<std::uint32_t>(r.height));
}

void AppendGlyph(std::vector<std::uint8_t>& buf, const machine::SkinGlyph& g)
{
    AppendUvRect(buf, g.uv);
    buf.push_back(static_cast<std::uint8_t>(g.bearing_x));
    buf.push_back(g.advance);
    buf.push_back(g.ink_w);
    buf.push_back(0U);
}

void AppendNineSlice(std::vector<std::uint8_t>& buf, const machine::SkinNineSlice& ns)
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

void AppendWindowFrame(std::vector<std::uint8_t>& buf, const machine::SkinWindowFrame& wf)
{
    AppendUvRect(buf, wf.tl);
    AppendUvRect(buf, wf.t);
    AppendUvRect(buf, wf.tr);
    AppendUvRect(buf, wf.l);
    AppendUvRect(buf, wf.fill);
    AppendUvRect(buf, wf.r);
    AppendUvRect(buf, wf.bl);
    AppendUvRect(buf, wf.b);
    AppendUvRect(buf, wf.br);
}

void AppendSfxClips(std::vector<std::uint8_t>& buf,
                    const std::array<machine::SkinSfxClip, machine::kSkinSfxCount>& clips)
{
    for (const machine::SkinSfxClip& clip : clips)
    {
        AppendU32(buf, clip.sample_rate);
        AppendU32(buf, static_cast<std::uint32_t>(clip.pcm.size()));
        for (const std::int16_t s : clip.pcm)
        {
            AppendLe(buf, static_cast<std::uint16_t>(s));
        }
    }
}

struct Reader
{
    std::span<const std::uint8_t> data;
    std::size_t pos = 0U;

    template <typename T> bool ReadLe(T& out) noexcept
    {
        if (pos + sizeof(T) > data.size())
        {
            return false;
        }
        out = core::ReadInt<T, false>(data.data() + pos);
        pos += sizeof(T);
        return true;
    }

    bool ReadU32(std::uint32_t& out) noexcept { return ReadLe(out); }

    bool ReadU64(std::uint64_t& out) noexcept { return ReadLe(out); }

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

    bool ReadUvRect(machine::SkinUvRect& r) noexcept
    {
        std::uint32_t w = 0U;
        std::uint32_t h = 0U;
        const bool ok = ReadF32(r.u0) && ReadF32(r.v0) && ReadF32(r.u1) && ReadF32(r.v1) &&
                        ReadU32(w) && ReadU32(h);
        r.width = static_cast<int>(w);
        r.height = static_cast<int>(h);
        return ok;
    }

    bool ReadGlyph(machine::SkinGlyph& g) noexcept
    {
        std::uint8_t bx = 0U;
        std::uint8_t pad = 0U;
        const bool ok =
            ReadUvRect(g.uv) && ReadLe(bx) && ReadLe(g.advance) && ReadLe(g.ink_w) && ReadLe(pad);
        g.bearing_x = static_cast<std::int8_t>(bx);
        return ok;
    }

    bool ReadNineSlice(machine::SkinNineSlice& ns) noexcept
    {
        return ReadF32(ns.u0) && ReadF32(ns.v0) && ReadF32(ns.u1) && ReadF32(ns.v1) &&
               ReadF32(ns.inner_u0) && ReadF32(ns.inner_v0) && ReadF32(ns.inner_u1) &&
               ReadF32(ns.inner_v1) && ReadF32(ns.border_l) && ReadF32(ns.border_t) &&
               ReadF32(ns.border_r) && ReadF32(ns.border_b);
    }

    bool ReadWindowFrame(machine::SkinWindowFrame& wf) noexcept
    {
        return ReadUvRect(wf.tl) && ReadUvRect(wf.t) && ReadUvRect(wf.tr) && ReadUvRect(wf.l) &&
               ReadUvRect(wf.fill) && ReadUvRect(wf.r) && ReadUvRect(wf.bl) && ReadUvRect(wf.b) &&
               ReadUvRect(wf.br);
    }

    bool ReadSfxClips(std::array<machine::SkinSfxClip, machine::kSkinSfxCount>& clips)
    {
        for (machine::SkinSfxClip& clip : clips)
        {
            std::uint32_t count = 0U;
            if (!ReadU32(clip.sample_rate) || !ReadU32(count) || count > kMaxSfxSamplesPerClip)
            {
                return false;
            }
            clip.pcm.resize(count);
            for (std::uint32_t i = 0U; i < count; ++i)
            {
                std::uint16_t raw = 0U;
                if (!ReadLe(raw))
                {
                    return false;
                }
                clip.pcm[i] = static_cast<std::int16_t>(raw);
            }
        }
        return true;
    }
};

}

std::filesystem::path SkinCachePath(const std::filesystem::path& cache_dir,
                                    std::uint64_t source_hash)
{
    return cache_dir / std::format("ui-atlas-{:016x}.raw", source_hash);
}

bool SaveSkinCache(const std::filesystem::path& path, const machine::BakedUiSkin& skin)
{
    if (!skin.Valid())
    {
        return false;
    }
    constexpr std::size_t kCacheHeaderReserve = 8192U;
    std::vector<std::uint8_t> buf;
    buf.reserve(skin.rgba.size() + skin.SfxBytes() + kCacheHeaderReserve);
    AppendU32(buf, kCacheMagic);
    AppendU32(buf, kCacheVersion);
    AppendU64(buf, skin.source_hash);
    AppendU32(buf, static_cast<std::uint32_t>(skin.width));
    AppendU32(buf, static_cast<std::uint32_t>(skin.height));
    AppendUvRect(buf, skin.panel_tile);
    for (const machine::SkinUvRect& t : skin.panel_tiles)
    {
        AppendUvRect(buf, t);
    }
    for (const std::uint32_t col : skin.panel_border_rgba)
    {
        AppendU32(buf, col);
    }
    AppendNineSlice(buf, skin.frame);
    AppendWindowFrame(buf, skin.window_frame);
    AppendUvRect(buf, skin.scrollbar_thumb);
    AppendUvRect(buf, skin.cursor);
    AppendUvRect(buf, skin.cursor_alt);
    for (const machine::SkinUvRect& b : skin.ps_buttons)
    {
        AppendUvRect(buf, b);
    }
    for (const machine::SkinGlyph& g : skin.font_ascii)
    {
        AppendGlyph(buf, g);
    }
    for (const machine::SkinUvRect& sym : skin.font_symbols)
    {
        AppendUvRect(buf, sym);
    }
    for (const machine::SkinUvRect& ic : skin.icons8)
    {
        AppendUvRect(buf, ic);
    }
    for (const machine::SkinUvRect& ic : skin.icons16)
    {
        AppendUvRect(buf, ic);
    }
    AppendSfxClips(buf, skin.sfx);
    buf.insert(buf.end(), skin.rgba.begin(), skin.rgba.end());
    return core::WriteFileAtomic(path, buf);
}

template <std::size_t N>
bool ReadUvArray(Reader& rd, std::array<machine::SkinUvRect, N>& arr) noexcept
{
    for (machine::SkinUvRect& r : arr)
    {
        if (!rd.ReadUvRect(r))
        {
            return false;
        }
    }
    return true;
}

bool ReadSkinMetadata(Reader& rd, machine::BakedUiSkin& tmp)
{
    if (!rd.ReadUvRect(tmp.panel_tile) || !ReadUvArray(rd, tmp.panel_tiles))
    {
        return false;
    }
    for (std::uint32_t& col : tmp.panel_border_rgba)
    {
        if (!rd.ReadU32(col))
        {
            return false;
        }
    }
    if (!rd.ReadNineSlice(tmp.frame) || !rd.ReadWindowFrame(tmp.window_frame) ||
        !rd.ReadUvRect(tmp.scrollbar_thumb) || !rd.ReadUvRect(tmp.cursor) ||
        !rd.ReadUvRect(tmp.cursor_alt) || !ReadUvArray(rd, tmp.ps_buttons))
    {
        return false;
    }
    for (machine::SkinGlyph& g : tmp.font_ascii)
    {
        if (!rd.ReadGlyph(g))
        {
            return false;
        }
    }
    return ReadUvArray(rd, tmp.font_symbols) && ReadUvArray(rd, tmp.icons8) &&
           ReadUvArray(rd, tmp.icons16) && rd.ReadSfxClips(tmp.sfx);
}

bool LoadSkinCache(const std::filesystem::path& path, std::uint64_t expected_hash,
                   machine::BakedUiSkin& out)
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
    machine::BakedUiSkin tmp;
    tmp.width = static_cast<int>(w);
    tmp.height = static_cast<int>(h);
    tmp.source_hash = hash;
    const std::size_t pixel_bytes =
        static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * kRgbaBytes;
    if (!ReadSkinMetadata(rd, tmp) || rd.pos + pixel_bytes != bytes->size())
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

bool SkinAtlas::LoadFromBaked(Backend* backend, const machine::BakedUiSkin& baked)
{
    Release(backend);
    m_attempted = true;
    if (backend == nullptr || !baked.Valid())
    {
        return false;
    }
    m_texture = backend->CreateTextureRgba8(baked.width, baked.height, baked.rgba, true);
    if (m_texture == kInvalidTexture)
    {
        return false;
    }
    m_atlas_bytes = baked.rgba.size();
    m_frame = baked.frame;
    m_window_frame = baked.window_frame;
    m_scrollbar_thumb = baked.scrollbar_thumb;
    m_panel_tile = baked.panel_tile;
    m_panel_tiles = baked.panel_tiles;
    m_panel_borders = baked.panel_border_rgba;
    m_cursor = baked.cursor;
    m_cursor_alt = baked.cursor_alt;
    m_ps_buttons = baked.ps_buttons;
    m_font_ascii = baked.font_ascii;
    m_font_symbols = baked.font_symbols;
    m_icons8 = baked.icons8;
    m_icons16 = baked.icons16;
    m_sfx = baked.sfx;
    m_sfx_bytes = baked.SfxBytes();
    return true;
}

bool SkinAtlas::EnsureLoaded(Backend* backend, psx::IDiscSource* disc,
                             const machine::IUiSkinProvider* provider,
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
    machine::BakedUiSkin baked;
    const std::filesystem::path cache_file =
        !cache_dir.empty() ? SkinCachePath(cache_dir, *hash) : std::filesystem::path{};
    if (!cache_file.empty() && LoadSkinCache(cache_file, *hash, baked))
    {
        core::Log::Info("ui", "loaded cached UI skin atlas ({}x{})", baked.width, baked.height);
        return LoadFromBaked(backend, baked);
    }
    if (!provider->Bake(*disc, baked))
    {
        core::Log::Warn("ui", "UI skin bake failed; falling back to modern style");
        return false;
    }
    if (!cache_file.empty())
    {
        (void)SaveSkinCache(cache_file, baked);
    }
    core::Log::Info("ui", "baked UI skin atlas from disc ({}x{})", baked.width, baked.height);
    return LoadFromBaked(backend, baked);
}

void SkinAtlas::PlaySfx(machine::SkinSfxId id, float gain)
{
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= m_sfx.size() || !m_sfx[idx].Valid() || gain <= 0.0F || m_sfx_open_failed)
    {
        return;
    }
    const machine::SkinSfxClip& clip = m_sfx[idx];
    if (!m_sfx_stream)
    {
        if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO))
        {
            m_sfx_open_failed = true;
            return;
        }
        const SDL_AudioSpec spec{
            .format = SDL_AUDIO_S16,
            .channels = kSfxChannels,
            .freq = static_cast<int>(clip.sample_rate),
        };
        m_sfx_stream.reset(
            SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr));
        if (!m_sfx_stream)
        {
            m_sfx_open_failed = true;
            return;
        }
        (void)SDL_ResumeAudioStreamDevice(m_sfx_stream.get());
    }
    (void)SDL_ClearAudioStream(m_sfx_stream.get());
    (void)SDL_SetAudioStreamGain(m_sfx_stream.get(), core::Clamp(gain, 0.0F, 1.0F));
    (void)SDL_PutAudioStreamData(m_sfx_stream.get(), clip.pcm.data(),
                                 static_cast<int>(clip.pcm.size() * sizeof(std::int16_t)));
}

void SkinAtlas::Release(Backend* backend)
{
    if (backend != nullptr && m_texture != kInvalidTexture)
    {
        backend->DestroyTexture(m_texture);
    }
    m_sfx_stream.reset();
    m_sfx_open_failed = false;
    m_texture = kInvalidTexture;
    m_atlas_bytes = 0U;
    m_sfx_bytes = 0U;
    m_attempted = false;
    m_frame = {};
    m_window_frame = {};
    m_scrollbar_thumb = {};
    m_panel_tile = {};
    m_panel_tiles = {};
    m_panel_borders = {};
    m_cursor = {};
    m_cursor_alt = {};
    m_ps_buttons = {};
    m_font_ascii = {};
    m_font_symbols = {};
    m_icons8 = {};
    m_icons16 = {};
    for (machine::SkinSfxClip& clip : m_sfx)
    {
        clip.pcm.clear();
        clip.pcm.shrink_to_fit();
        clip.sample_rate = machine::kSkinSfxSampleRate;
    }
}

}

namespace engine::theme
{

UiTheme MakeGameTheme(const ui::SkinAtlas* skin, bool game_style, float anim_time_sec) noexcept
{
    if (skin == nullptr || !skin->Loaded())
    {
        return MakeNeutralTheme();
    }
    UiTheme t;
    t.game_skin = true;
    t.game_style = game_style;
    t.anim_time_sec = anim_time_sec;
    t.backdrop = game_style ? kGameNativeBackdrop : kGameBackdrop;
    t.rail = game_style ? kGameNativeRail : kGameRail;
    t.card = game_style ? kGameNativeCard : kGameCard;
    t.card_active = game_style ? kGameNativeCardActive : kGameCardActive;
    t.border = game_style ? kGameNativeBorder : kGameBorder;
    t.accent = game_style ? kGameNativeGold : kGameAccent;
    t.accent_tint = kGameAccentTint;
    t.text_primary = kGameTextPrimary;
    t.text_secondary = kGameTextSecondary;
    t.text_muted = kGameTextMuted;
    t.danger = kDanger;
    t.skin_tex = skin->Texture();
    const machine::SkinNineSlice& f = skin->Frame();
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
    t.window_frame = skin->WindowFrame();
    t.scrollbar_thumb = skin->ScrollbarThumb();
    t.panel_tile = skin->PanelTile();
    t.panel_tiles = skin->PanelTiles();
    t.cursor = skin->Cursor();
    t.cursor_alt = skin->CursorAlt();
    t.ps_buttons = skin->PsButtons();
    t.font_ascii = skin->FontAscii();
    t.font_symbols = skin->FontSymbols();
    t.icons8 = skin->Icons8();
    t.icons16 = skin->Icons16();
    return t;
}

}
