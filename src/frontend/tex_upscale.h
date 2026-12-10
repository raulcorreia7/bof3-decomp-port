#pragma once

#include "frontend/video_sdl3.h"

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

void DecodePsxRegionToRgba(std::span<const std::uint16_t> vram_shadow, int page_x, int page_y,
                           int bpp, std::uint16_t clut, int u0, int v0, int w, int h,
                           std::span<std::uint32_t> out_rgba) noexcept;

void UpscaleTextureRgba(std::span<const std::uint32_t> src, int w, int h, int scale,
                        const TexWindowParams& twin, std::span<std::uint32_t> dst,
                        TextureScaleAlgo algo = TextureScaleAlgo::Xbrz,
                        std::span<std::uint32_t> scratch = {}) noexcept;

}
