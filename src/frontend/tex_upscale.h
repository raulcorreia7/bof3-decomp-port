#pragma once

#include <cstdint>
#include <span>

namespace frontend
{

struct TexWindowParams
{
    std::uint8_t mask_x = 0xFFU;
    std::uint8_t mask_y = 0xFFU;
    std::uint8_t off_x = 0U;
    std::uint8_t off_y = 0U;
    int origin_u = 0;
    int origin_v = 0;
    bool active = false;
};

// Decode a PS1 VRAM region (from the 1024x512 RGB5551 shadow) into RGBA8888 after CLUT lookup.
// Transparent PS1 pixels (RGB5551 == 0x0000) become 0x00000000U; STP bit maps to alpha 0xFF/0x00.
void DecodePsxRegionToRgba(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                           int bpp, std::uint16_t clut, int u0, int v0, int w, int h,
                           std::span<std::uint32_t> out_rgba) noexcept;

// Upscale an RGBA8888 PS1 texture by 2x or 4x using an edge-directed xBRZ-style 5x5 scaler.
// Preserves PS1 transparent pixels (0x00000000U) without dark halos and keeps STP alpha intact.
void UpscaleTextureRgba(std::span<const std::uint32_t> src, int w, int h, int scale,
                        const TexWindowParams& twin, std::span<std::uint32_t> dst) noexcept;

} // namespace frontend
