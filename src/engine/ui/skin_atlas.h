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
    bool EnsureLoaded(IBackend* backend, psx::IDiscSource* disc, const IUiSkinProvider* provider,
                      const std::filesystem::path& cache_dir);

    // Load directly from an already-baked skin (used by tests without a real disc).
    bool LoadFromBaked(IBackend* backend, const BakedUiSkin& baked);

    void Release(IBackend* backend);

    [[nodiscard]] bool Loaded() const noexcept { return m_texture != kInvalidTexture; }

    [[nodiscard]] bool Attempted() const noexcept { return m_attempted; }

    [[nodiscard]] std::size_t AtlasBytes() const noexcept { return m_atlas_bytes; }

    [[nodiscard]] TextureHandle Texture() const noexcept { return m_texture; }

    [[nodiscard]] const SkinNineSlice& Frame() const noexcept { return m_frame; }

    [[nodiscard]] const SkinUvRect& PanelTile() const noexcept { return m_panel_tile; }

    [[nodiscard]] const SkinUvRect& Cursor() const noexcept { return m_cursor; }

    [[nodiscard]] const std::array<SkinUvRect, kSkinPsButtonCount>& PsButtons() const noexcept
    {
        return m_ps_buttons;
    }

    [[nodiscard]] const std::array<SkinUvRect, kSkinAsciiCount>& FontAscii() const noexcept
    {
        return m_font_ascii;
    }

private:
    TextureHandle m_texture = kInvalidTexture;
    std::size_t m_atlas_bytes = 0U;
    bool m_attempted = false;
    SkinNineSlice m_frame{};
    SkinUvRect m_panel_tile{};
    SkinUvRect m_cursor{};
    std::array<SkinUvRect, kSkinPsButtonCount> m_ps_buttons{};
    std::array<SkinUvRect, kSkinAsciiCount> m_font_ascii{};
};

[[nodiscard]] std::filesystem::path SkinCachePath(const std::filesystem::path& cache_dir,
                                                  std::uint64_t source_hash);
[[nodiscard]] bool SaveSkinCache(const std::filesystem::path& path, const BakedUiSkin& skin);
[[nodiscard]] bool LoadSkinCache(const std::filesystem::path& path, std::uint64_t expected_hash,
                                 BakedUiSkin& out);

} // namespace engine::ui
