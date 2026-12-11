#pragma once

#include "core/math.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace psx
{

inline constexpr std::size_t kCanonicalVramWidth = 1024U;
inline constexpr std::size_t kCanonicalVramHeight = 512U;
inline constexpr std::size_t kCanonicalVramBytes =
    kCanonicalVramWidth * kCanonicalVramHeight * sizeof(std::uint16_t);
inline constexpr int kRetailViewportWidth = 320;
inline constexpr int kMaxWidescreenExtraCols = 120;

namespace detail
{
inline int& WidescreenHostExtraColsSlot() noexcept
{
    static int s_extra_cols = 0;
    return s_extra_cols;
}
} // namespace detail

inline void SetWidescreenHostExtraCols(int extra_cols) noexcept
{
    detail::WidescreenHostExtraColsSlot() = core::Clamp(extra_cols, 0, kMaxWidescreenExtraCols);
}

[[nodiscard]] inline int WidescreenHostExtraCols() noexcept
{
    return detail::WidescreenHostExtraColsSlot();
}

struct FrameInfo
{
    int display_x = 0;
    int display_y = 0;
    int display_w = kRetailViewportWidth;
    int display_h = 240;
    bool color_24bit = false;
    bool display_on = false;
    std::uint64_t vsync = 0;
};

struct VideoTexpageMode
{
    std::uint32_t tex_x = 0;
    std::uint32_t tex_y = 0;
    std::uint32_t semi_transparency = 0;
    std::uint32_t bpp = 0;
    std::uint32_t dither = 0;
    std::uint32_t dfe = 0;
    std::uint32_t tex_y_extra_vram = 0;
    std::uint32_t tex_flip_x = 0;
    std::uint32_t tex_flip_y = 0;
};

struct VideoDisplayMode
{
    unsigned int horizontal_resolution = 0;
    unsigned int vertical_resolution = 0;
    unsigned int pal = 0;
    unsigned int rgb24 = 0;
    unsigned int interlaced = 0;
    unsigned int horizontal_resolution_384 = 0;
    unsigned int reversed = 0;
};

struct VideoRect
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t w = 0;
    std::int16_t h = 0;
};

using Gp0PacketObserverFn = void (*)(std::span<const std::uint32_t> words);

void SetGp0PacketObserver(Gp0PacketObserverFn observer) noexcept;
void ResetGpuGlobals() noexcept;
[[nodiscard]] std::size_t GpuGlobalsSnapshotSize() noexcept;
[[nodiscard]] bool CaptureGpuGlobalsSnapshot(std::vector<std::uint8_t>& out);
[[nodiscard]] bool ValidateGpuGlobalsSnapshot(std::span<const std::uint8_t> data) noexcept;
[[nodiscard]] bool RestoreGpuGlobalsSnapshot(std::span<const std::uint8_t> data) noexcept;

class IVideo
{
public:
    virtual ~IVideo() = default;

    virtual void Reset() = 0;
    virtual void HardReset() = 0;
    virtual void DisplayEnable(bool on) = 0;
    virtual void DisplayArea(unsigned int x, unsigned int y) = 0;
    virtual void DisplayHorizontalRange(unsigned int start, unsigned int end) = 0;
    virtual void DisplayVerticalRange(unsigned int start, unsigned int end) = 0;
    virtual void SetDisplayMode(const VideoDisplayMode& mode) = 0;
    virtual void SetTexpageMode(const VideoTexpageMode& mode) = 0;
    virtual void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                                  unsigned int off_y) = 0;
    virtual void SetAreaStart(int x, int y) = 0;
    virtual void SetAreaEnd(int x, int y) = 0;
    virtual void SetOffset(int x, int y) = 0;
    virtual void SetMask(int set_mask, int check_mask) = 0;
    virtual void ClearImage(const VideoRect& rect, std::uint8_t r, std::uint8_t g,
                            std::uint8_t b) = 0;
    virtual void LoadImage(const VideoRect& rect, const std::uint32_t* pixels) = 0;
    virtual void StoreImage(const VideoRect& rect, std::uint32_t* pixels) = 0;
    virtual void MoveImage(const VideoRect& rect, unsigned int dst_x, unsigned int dst_y) = 0;
    virtual int PushPrim(const std::uint32_t* packets, int max_len) = 0;
    virtual void FlushBuffer() = 0;
    virtual int ExequeSync() = 0;

    [[nodiscard]] virtual FrameInfo GetFrameInfo() const = 0;
    [[nodiscard]] virtual bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                               std::vector<std::uint8_t>& gpu_out) = 0;
    [[nodiscard]] virtual bool RestoreSnapshot(std::span<const std::uint8_t> vram_in,
                                               std::span<const std::uint8_t> gpu_in) = 0;
};

[[nodiscard]] IVideo* ActiveVideo() noexcept;
IVideo* SetActiveVideo(IVideo* video) noexcept;

} // namespace psx
