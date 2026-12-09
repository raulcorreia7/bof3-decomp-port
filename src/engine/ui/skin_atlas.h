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

    bool EnsureLoaded(Backend* backend, psx::IDiscSource* disc,
                      const machine::IUiSkinProvider* provider,
                      const std::filesystem::path& cache_dir);
    bool LoadFromBaked(Backend* backend, const machine::BakedUiSkin& baked);
    void Release(Backend* backend);
    void PlaySfx(machine::SkinSfxId id, float gain);

    [[nodiscard]] bool Loaded() const noexcept { return m_texture != kInvalidTexture; }

    [[nodiscard]] bool Attempted() const noexcept { return m_attempted; }

    [[nodiscard]] std::size_t AtlasBytes() const noexcept { return m_atlas_bytes; }

    [[nodiscard]] std::size_t SfxBytes() const noexcept { return m_sfx_bytes; }

    [[nodiscard]] std::size_t TotalBytes() const noexcept { return m_atlas_bytes + m_sfx_bytes; }

    [[nodiscard]] TextureHandle Texture() const noexcept { return m_texture; }

    [[nodiscard]] const machine::SkinNineSlice& Frame() const noexcept { return m_frame; }

    [[nodiscard]] const machine::SkinWindowFrame& WindowFrame() const noexcept
    {
        return m_window_frame;
    }

    [[nodiscard]] const machine::SkinUvRect& ScrollbarThumb() const noexcept
    {
        return m_scrollbar_thumb;
    }

    [[nodiscard]] const machine::SkinUvRect& PanelTile() const noexcept { return m_panel_tile; }

    [[nodiscard]] const std::array<machine::SkinUvRect, machine::kSkinWindowStyleCount>&
    PanelTiles() const noexcept
    {
        return m_panel_tiles;
    }

    [[nodiscard]] const std::array<std::uint32_t, machine::kSkinWindowStyleCount>&
    PanelBorders() const noexcept
    {
        return m_panel_borders;
    }

    [[nodiscard]] const machine::SkinUvRect& Cursor() const noexcept { return m_cursor; }

    [[nodiscard]] const machine::SkinUvRect& CursorAlt() const noexcept { return m_cursor_alt; }

    [[nodiscard]] const std::array<machine::SkinUvRect, machine::kSkinPsButtonCount>&
    PsButtons() const noexcept
    {
        return m_ps_buttons;
    }

    [[nodiscard]] const std::array<machine::SkinGlyph, machine::kSkinAsciiCount>&
    FontAscii() const noexcept
    {
        return m_font_ascii;
    }

    [[nodiscard]] const std::array<machine::SkinUvRect, machine::kSkinSymbolCount>&
    FontSymbols() const noexcept
    {
        return m_font_symbols;
    }

    [[nodiscard]] const std::array<machine::SkinUvRect, machine::kSkinIcon8Count>&
    Icons8() const noexcept
    {
        return m_icons8;
    }

    [[nodiscard]] const std::array<machine::SkinUvRect, machine::kSkinIcon16Count>&
    Icons16() const noexcept
    {
        return m_icons16;
    }

    [[nodiscard]] bool HasSfx(machine::SkinSfxId id) const noexcept
    {
        const auto idx = static_cast<std::size_t>(id);
        return idx < m_sfx.size() && m_sfx[idx].Valid();
    }

private:
    TextureHandle m_texture = kInvalidTexture;
    std::size_t m_atlas_bytes = 0U;
    std::size_t m_sfx_bytes = 0U;
    bool m_attempted = false;
    machine::SkinNineSlice m_frame{};
    machine::SkinWindowFrame m_window_frame{};
    machine::SkinUvRect m_scrollbar_thumb{};
    machine::SkinUvRect m_panel_tile{};
    std::array<machine::SkinUvRect, machine::kSkinWindowStyleCount> m_panel_tiles{};
    std::array<std::uint32_t, machine::kSkinWindowStyleCount> m_panel_borders{};
    machine::SkinUvRect m_cursor{};
    machine::SkinUvRect m_cursor_alt{};
    std::array<machine::SkinUvRect, machine::kSkinPsButtonCount> m_ps_buttons{};
    std::array<machine::SkinGlyph, machine::kSkinAsciiCount> m_font_ascii{};
    std::array<machine::SkinUvRect, machine::kSkinSymbolCount> m_font_symbols{};
    std::array<machine::SkinUvRect, machine::kSkinIcon8Count> m_icons8{};
    std::array<machine::SkinUvRect, machine::kSkinIcon16Count> m_icons16{};
    std::array<machine::SkinSfxClip, machine::kSkinSfxCount> m_sfx{};
    UniqueAudioStream m_sfx_stream;
    bool m_sfx_open_failed = false;
};

[[nodiscard]] std::filesystem::path SkinCachePath(const std::filesystem::path& cache_dir,
                                                  std::uint64_t source_hash);
[[nodiscard]] bool SaveSkinCache(const std::filesystem::path& path,
                                 const machine::BakedUiSkin& skin);
[[nodiscard]] bool LoadSkinCache(const std::filesystem::path& path, std::uint64_t expected_hash,
                                 machine::BakedUiSkin& out);

}
