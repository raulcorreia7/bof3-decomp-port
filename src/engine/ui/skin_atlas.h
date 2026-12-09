#pragma once

#include "engine/audio_out.h"
#include "engine/ui/backend.h"
#include "machine/ui_skin.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace psx
{
class IDiscSource;
}

namespace engine::ui
{

class SkinAtlas
{
public:
    SkinAtlas() = default;
    ~SkinAtlas() = default;

    SkinAtlas(const SkinAtlas&) = delete;
    SkinAtlas& operator=(const SkinAtlas&) = delete;

    bool EnsureLoaded(Backend* backend, psx::IDiscSource* disc, const IUiSkinProvider* provider,
                      const std::filesystem::path& cache_dir);
    bool LoadFromBaked(Backend* backend, const BakedUiSkin& baked);
    void Release(Backend* backend);
    void PlaySfx(SkinSfxId id, float gain);

    [[nodiscard]] bool Loaded() const noexcept { return m_texture != kInvalidTexture; }

    [[nodiscard]] bool Attempted() const noexcept { return m_attempted; }

    [[nodiscard]] std::size_t AtlasBytes() const noexcept { return m_atlas_bytes; }

    [[nodiscard]] std::size_t SfxBytes() const noexcept { return m_sfx_bytes; }

    [[nodiscard]] std::size_t TotalBytes() const noexcept { return m_atlas_bytes + m_sfx_bytes; }

    [[nodiscard]] TextureHandle Texture() const noexcept { return m_texture; }

    [[nodiscard]] const SkinNineSlice& Frame() const noexcept { return m_frame; }

    [[nodiscard]] const SkinWindowFrame& WindowFrame() const noexcept { return m_window_frame; }

    [[nodiscard]] const SkinUvRect& ScrollbarThumb() const noexcept { return m_scrollbar_thumb; }

    [[nodiscard]] const SkinUvRect& PanelTile() const noexcept { return m_panel_tile; }

    [[nodiscard]] const std::array<SkinUvRect, kSkinWindowStyleCount>& PanelTiles() const noexcept
    {
        return m_panel_tiles;
    }

    [[nodiscard]] const std::array<std::uint32_t, kSkinWindowStyleCount>&
    PanelBorders() const noexcept
    {
        return m_panel_borders;
    }

    [[nodiscard]] const SkinUvRect& Cursor() const noexcept { return m_cursor; }

    [[nodiscard]] const SkinUvRect& CursorAlt() const noexcept { return m_cursor_alt; }

    [[nodiscard]] const std::array<SkinUvRect, kSkinPsButtonCount>& PsButtons() const noexcept
    {
        return m_ps_buttons;
    }

    [[nodiscard]] const std::array<SkinGlyph, kSkinAsciiCount>& FontAscii() const noexcept
    {
        return m_font_ascii;
    }

    [[nodiscard]] const std::array<SkinUvRect, kSkinSymbolCount>& FontSymbols() const noexcept
    {
        return m_font_symbols;
    }

    [[nodiscard]] const std::array<SkinUvRect, kSkinIcon8Count>& Icons8() const noexcept
    {
        return m_icons8;
    }

    [[nodiscard]] const std::array<SkinUvRect, kSkinIcon16Count>& Icons16() const noexcept
    {
        return m_icons16;
    }

    [[nodiscard]] bool HasSfx(SkinSfxId id) const noexcept
    {
        const auto idx = static_cast<std::size_t>(id);
        return idx < m_sfx.size() && m_sfx[idx].Valid();
    }

private:
    TextureHandle m_texture = kInvalidTexture;
    std::size_t m_atlas_bytes = 0U;
    std::size_t m_sfx_bytes = 0U;
    bool m_attempted = false;
    SkinNineSlice m_frame{};
    SkinWindowFrame m_window_frame{};
    SkinUvRect m_scrollbar_thumb{};
    SkinUvRect m_panel_tile{};
    std::array<SkinUvRect, kSkinWindowStyleCount> m_panel_tiles{};
    std::array<std::uint32_t, kSkinWindowStyleCount> m_panel_borders{};
    SkinUvRect m_cursor{};
    SkinUvRect m_cursor_alt{};
    std::array<SkinUvRect, kSkinPsButtonCount> m_ps_buttons{};
    std::array<SkinGlyph, kSkinAsciiCount> m_font_ascii{};
    std::array<SkinUvRect, kSkinSymbolCount> m_font_symbols{};
    std::array<SkinUvRect, kSkinIcon8Count> m_icons8{};
    std::array<SkinUvRect, kSkinIcon16Count> m_icons16{};
    std::array<SkinSfxClip, kSkinSfxCount> m_sfx{};
    UniqueAudioStream m_sfx_stream;
    bool m_sfx_open_failed = false;
};

[[nodiscard]] std::filesystem::path SkinCachePath(const std::filesystem::path& cache_dir,
                                                  std::uint64_t source_hash);
[[nodiscard]] bool SaveSkinCache(const std::filesystem::path& path, const BakedUiSkin& skin);
[[nodiscard]] bool LoadSkinCache(const std::filesystem::path& path, std::uint64_t expected_hash,
                                 BakedUiSkin& out);

}
