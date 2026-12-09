#pragma once

#include "engine/ui/backend.h"
#include "machine/ui_skin.h"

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

    // Lazy load: decodes/reads cache only on first call when enabled; returns true if skin ready.
    bool EnsureLoaded(Backend* backend, psx::IDiscSource* disc,
                      const machine::IUiSkinProvider* provider,
                      const std::filesystem::path& cache_dir);

    // Load directly from an already-baked skin (used by tests without a real disc).
    bool LoadFromBaked(Backend* backend, const machine::BakedUiSkin& baked);

    void Release(Backend* backend);

    [[nodiscard]] bool Loaded() const noexcept { return m_texture != kInvalidTexture; }

    [[nodiscard]] bool Attempted() const noexcept { return m_attempted; }

    [[nodiscard]] std::size_t AtlasBytes() const noexcept { return m_atlas_bytes; }

    [[nodiscard]] TextureHandle Texture() const noexcept { return m_texture; }

    [[nodiscard]] const machine::SkinNineSlice& Frame() const noexcept { return m_frame; }

    [[nodiscard]] const machine::SkinUvRect& PanelTile() const noexcept { return m_panel_tile; }

    [[nodiscard]] const machine::SkinUvRect& Cursor() const noexcept { return m_cursor; }

    [[nodiscard]] const std::array<machine::SkinUvRect, machine::kSkinPsButtonCount>&
    PsButtons() const noexcept
    {
        return m_ps_buttons;
    }

    [[nodiscard]] const std::array<machine::SkinUvRect, machine::kSkinAsciiCount>&
    FontAscii() const noexcept
    {
        return m_font_ascii;
    }

private:
    TextureHandle m_texture = kInvalidTexture;
    std::size_t m_atlas_bytes = 0U;
    bool m_attempted = false;
    machine::SkinNineSlice m_frame{};
    machine::SkinUvRect m_panel_tile{};
    machine::SkinUvRect m_cursor{};
    std::array<machine::SkinUvRect, machine::kSkinPsButtonCount> m_ps_buttons{};
    std::array<machine::SkinUvRect, machine::kSkinAsciiCount> m_font_ascii{};
};

[[nodiscard]] std::filesystem::path SkinCachePath(const std::filesystem::path& cache_dir,
                                                  std::uint64_t source_hash);
[[nodiscard]] bool SaveSkinCache(const std::filesystem::path& path,
                                 const machine::BakedUiSkin& skin);
[[nodiscard]] bool LoadSkinCache(const std::filesystem::path& path, std::uint64_t expected_hash,
                                 machine::BakedUiSkin& out);

} // namespace engine::ui
