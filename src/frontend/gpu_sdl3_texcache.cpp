#include "core/hash.h"
#include "core/math.h"
#include "frontend/tex_upscale.h"
#include "frontend/video_sdl3.h"
#include "gpu_sdl3_internal.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <unordered_map>
#include <utility>

namespace frontend::gpu_detail
{

std::size_t TexScaleKeyHash::operator()(const TexScaleKey& k) const noexcept
{
    constexpr std::size_t kKeyBytes = 24U;
    constexpr std::size_t kOffClut = 8U;
    constexpr std::size_t kOffTwin = 16U;
    constexpr std::size_t kOffW = 20U;
    constexpr std::size_t kOffH = 22U;
    std::array<std::uint8_t, kKeyBytes> buf{};
    std::memcpy(buf.data(), &k.tex_hash, sizeof(k.tex_hash));
    std::memcpy(buf.data() + kOffClut, &k.clut_hash, sizeof(k.clut_hash));
    std::memcpy(buf.data() + kOffTwin, &k.twin, sizeof(k.twin));
    std::memcpy(buf.data() + kOffW, &k.tex_w, sizeof(k.tex_w));
    std::memcpy(buf.data() + kOffH, &k.tex_h, sizeof(k.tex_h));
    std::uint64_t h = core::Fnv1a64(buf);
    constexpr unsigned kMixShift = 13U;
    constexpr unsigned kAlgoShift = 21U;
    h ^= (static_cast<std::uint64_t>(k.bpp) << 1U) ^
         (static_cast<std::uint64_t>(k.scale) << kMixShift) ^
         (static_cast<std::uint64_t>(k.algo) << kAlgoShift);
    return static_cast<std::size_t>(h);
}

namespace
{

constexpr int kTileShift = 4;
constexpr int kTileCols = kVramWidth >> kTileShift;
constexpr int kPageUnitW = 64;
constexpr int kPageH = 256;
constexpr int kPageMask = 255;
constexpr unsigned kTpagePageMask = 0x019FU;
constexpr unsigned kBppShift = 7U;
constexpr unsigned kPageYShift = 4U;
constexpr unsigned kPageXMask = 0x0FU;
constexpr unsigned kClutMaskX = 63U;
constexpr unsigned kClutMaskY = 511U;
constexpr unsigned kClutShiftY = 6U;
constexpr int kClutUnitX = 16;
constexpr int kClut4Count = 16;
constexpr int kClut8Count = 256;
constexpr std::uint64_t kFnvPrime = 0x00000100000001B3ULL;
constexpr std::uint64_t kFnvBasis = 0xCBF29CE484222325ULL;

std::uint64_t TileRowMask(int x0, int x1) noexcept
{
    const int t0 = core::Clamp(x0 >> kTileShift, 0, kTileCols - 1);
    const int t1 = core::Clamp((x1 - 1) >> kTileShift, t0, kTileCols - 1);
    const int count = t1 - t0 + 1;
    if (count >= kTileCols)
    {
        return ~0ULL;
    }
    return ((1ULL << static_cast<unsigned>(count)) - 1ULL) << static_cast<unsigned>(t0);
}

bool RectContains(const SDL_Rect& outer, const SDL_Rect& inner) noexcept
{
    return outer.x <= inner.x && outer.y <= inner.y && (outer.x + outer.w) >= (inner.x + inner.w) &&
           (outer.y + outer.h) >= (inner.y + inner.h);
}

SDL_Rect IntersectRect(const SDL_Rect& a, const SDL_Rect& b) noexcept
{
    const int x0 = std::max(a.x, b.x);
    const int y0 = std::max(a.y, b.y);
    const int x1 = std::min(a.x + a.w, b.x + b.w);
    const int y1 = std::min(a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0)
    {
        return {0, 0, 0, 0};
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

std::uint64_t MixRectIntoHash(std::uint64_t base_hash, int rx, int ry, int rw, int rh) noexcept
{
    const std::array<std::int32_t, 4> dims{rx, ry, rw, rh};
    std::uint64_t h = base_hash;
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(dims.data());
    for (std::size_t i = 0; i < sizeof(dims); ++i)
    {
        h ^= bytes[i];
        h *= kFnvPrime;
    }
    return h;
}

std::uint64_t HashShadowRect(const SDL_Rect& r) noexcept
{
    const auto& shadow = ActiveGpu().rgb24_shadow;
    std::uint64_t h = kFnvBasis;
    const std::size_t row_bytes = static_cast<std::size_t>(r.w) * sizeof(std::uint16_t);
    for (int row = 0; row < r.h; ++row)
    {
        const auto* ptr = reinterpret_cast<const std::uint8_t*>(
            shadow.data() + (static_cast<std::size_t>(r.y + row) * kVramWidth) +
            static_cast<std::size_t>(r.x));
        for (std::size_t i = 0; i < row_bytes; ++i)
        {
            h ^= ptr[i];
            h *= kFnvPrime;
        }
    }
    return h;
}

bool ComputeClutHash(int bpp, std::uint16_t clut, std::uint64_t& out_hash) noexcept
{
    if (bpp >= 2)
    {
        out_hash = 0U;
        return true;
    }
    const int count = (bpp == 0) ? kClut4Count : kClut8Count;
    const int cx = static_cast<int>(clut & kClutMaskX) * kClutUnitX;
    const int cy = static_cast<int>((clut >> kClutShiftY) & kClutMaskY);
    const int first_w = std::min(count, kVramWidth - cx);
    if (!AreShadowTilesValid({cx, cy, first_w, 1}))
    {
        return false;
    }
    if (first_w < count && !AreShadowTilesValid({0, cy, count - first_w, 1}))
    {
        return false;
    }
    std::array<std::uint16_t, kClut8Count> words{};
    const auto* row = ActiveGpu().rgb24_shadow.data() + (static_cast<std::size_t>(cy) * kVramWidth);
    std::memcpy(words.data(), row + cx, static_cast<std::size_t>(first_w) * sizeof(std::uint16_t));
    if (first_w < count)
    {
        std::memcpy(words.data() + first_w, row,
                    static_cast<std::size_t>(count - first_w) * sizeof(std::uint16_t));
    }
    out_hash = core::Fnv1a64({reinterpret_cast<const std::uint8_t*>(words.data()),
                              static_cast<std::size_t>(count) * sizeof(std::uint16_t)});
    return true;
}

constexpr int kTexels4bpp = 4;
constexpr int kTexels8bpp = 2;
constexpr int kScale2x = 2;
constexpr int kScale4x = 4;

int TexelsPerWord(int bpp) noexcept
{
    if (bpp == 0)
    {
        return kTexels4bpp;
    }
    return bpp == 1 ? kTexels8bpp : 1;
}

struct SampledPageSpec
{
    int page_x = 0;
    int page_y = 0;
    int bpp = 0;
    int texels_per_word = kTexels4bpp;
    SDL_Rect page_vram{0, 0, 0, 0};
    SDL_Rect need_vram{0, 0, 0, 0};
    bool has_window = false;
};

void ComputeSampledTexelBounds(const GpuVertex& v, bool has_window, int& min_u, int& max_u,
                               int& min_v, int& max_v) noexcept
{
    min_u = 0;
    max_u = kPageMask;
    min_v = 0;
    max_v = kPageMask;
    if (has_window)
    {
        const auto mx = static_cast<int>(v.twin & kByteMask);
        const auto my = static_cast<int>((v.twin >> kByteShift) & kByteMask);
        const auto ox = static_cast<int>((v.twin >> kHalfWordShift) & kByteMask);
        const auto oy = static_cast<int>((v.twin >> kTopByteShift) & kByteMask);
        min_u = ox;
        max_u = ox | mx;
        min_v = oy;
        max_v = oy | my;
        return;
    }
    const bool wrap_u =
        (v.u_max - v.u_min >= kPageMask) || ((v.u_min & ~kPageMask) != (v.u_max & ~kPageMask));
    const bool wrap_v =
        (v.v_max - v.v_min >= kPageMask) || ((v.v_min & ~kPageMask) != (v.v_max & ~kPageMask));
    if (!wrap_u)
    {
        min_u = v.u_min & kPageMask;
        max_u = v.u_max & kPageMask;
    }
    if (!wrap_v)
    {
        min_v = v.v_min & kPageMask;
        max_v = v.v_max & kPageMask;
    }
}

bool BuildSampledPageSpec(const GpuVertex& v, SampledPageSpec& out) noexcept
{
    out.bpp = std::min(static_cast<int>((v.tpage >> kBppShift) & kTwoBitMask), 2);
    out.page_x = static_cast<int>(v.tpage & kPageXMask) * kPageUnitW;
    out.page_y = static_cast<int>((v.tpage >> kPageYShift) & 1U) * kPageH;
    out.texels_per_word = TexelsPerWord(out.bpp);
    const int page_words_w = kPageH / out.texels_per_word;
    if (out.page_x + page_words_w > kVramWidth)
    {
        return false;
    }
    out.page_vram = {out.page_x, out.page_y, page_words_w, kPageH};
    out.has_window = (v.twin != kDefaultTwin);

    int min_u = 0;
    int max_u = 0;
    int min_v = 0;
    int max_v = 0;
    ComputeSampledTexelBounds(v, out.has_window, min_u, max_u, min_v, max_v);
    const int x0 = out.page_x + (min_u / out.texels_per_word);
    const int x1 = out.page_x + (max_u / out.texels_per_word) + 1;
    out.need_vram = {x0, out.page_y + min_v, x1 - x0, max_v - min_v + 1};
    return out.need_vram.w > 0 && out.need_vram.h > 0 &&
           (out.need_vram.x + out.need_vram.w) <= kVramWidth &&
           (out.need_vram.y + out.need_vram.h) <= kVramHeight;
}

VramUploadEntry* FindCoveringUploadEntry(const SDL_Rect& need_vram) noexcept
{
    for (VramUploadEntry& entry : ActiveGpu().upload_cache)
    {
        if (entry.valid && RectContains(entry.rect, need_vram))
        {
            return &entry;
        }
    }
    return nullptr;
}

bool ResolveRegionAndHash(const SampledPageSpec& spec, SDL_Rect& out_vram,
                          std::uint64_t& out_hash) noexcept
{
    if (VramUploadEntry* entry = FindCoveringUploadEntry(spec.need_vram))
    {
        entry->last_used = ++ActiveGpu().upload_cache_clock;
        SDL_Rect region = IntersectRect(entry->rect, spec.page_vram);
        if (spec.has_window)
        {
            region = IntersectRect(region, spec.need_vram);
        }
        if (region.w <= 0 || region.h <= 0)
        {
            return false;
        }
        out_vram = region;
        const bool exact = region.x == entry->rect.x && region.y == entry->rect.y &&
                           region.w == entry->rect.w && region.h == entry->rect.h;
        out_hash = exact ? entry->hash
                         : MixRectIntoHash(entry->hash, region.x - entry->rect.x,
                                           region.y - entry->rect.y, region.w, region.h);
        return true;
    }
    if (!AreShadowTilesValid(spec.need_vram))
    {
        return false;
    }
    out_vram = spec.need_vram;
    out_hash = HashShadowRect(spec.need_vram);
    return true;
}

bool EnsureTexScaleTransfer(Uint32 need_bytes)
{
    auto& gpu = ActiveGpu();
    if (gpu.tex_scale_transfer && gpu.tex_scale_transfer_bytes >= need_bytes)
    {
        return true;
    }
    const auto full_page = static_cast<Uint32>(kPageH * gpu.texture_scale) *
                           static_cast<Uint32>(kPageH * gpu.texture_scale) * kRgbaBytesPerPixel;
    const Uint32 alloc_bytes = std::max(need_bytes, full_page);
    if (gpu.tex_scale_transfer)
    {
        SubmitCmdAndWait();
        SDL_WaitForGPUIdle(gpu.device.get());
        gpu.tex_scale_transfer.Reset();
    }
    SDL_GPUDevice* dev = gpu.device.get();
    const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, alloc_bytes, 0};
    gpu.tex_scale_transfer.Reset(dev, SDL_CreateGPUTransferBuffer(dev, &info));
    gpu.tex_scale_transfer_bytes = gpu.tex_scale_transfer ? alloc_bytes : 0U;
    gpu.tex_scale_transfer_used = 0U;
    gpu.tex_scale_transfer_cycle = true;
    return static_cast<bool>(gpu.tex_scale_transfer);
}

using TexScaleMap = std::unordered_map<TexScaleKey, TexScaleEntry, TexScaleKeyHash>;

TexScaleMap::iterator FindEvictionVictim(TexScaleMap& cache, std::uint64_t pinned_clock) noexcept
{
    auto victim = cache.end();
    for (auto it = cache.begin(); it != cache.end(); ++it)
    {
        if (it->second.last_used > pinned_clock)
        {
            continue;
        }
        if (victim == cache.end() || it->second.last_used < victim->second.last_used)
        {
            victim = it;
        }
    }
    return victim;
}

void EvictForBudget(std::uint64_t need_bytes, std::uint64_t pinned_clock)
{
    auto& gpu = ActiveGpu();
    while (gpu.tex_scale_cache_bytes + need_bytes > gpu.tex_scale_budget_bytes &&
           !gpu.tex_scale_cache.empty())
    {
        const auto victim = FindEvictionVictim(gpu.tex_scale_cache, pinned_clock);
        if (victim == gpu.tex_scale_cache.end())
        {
            break;
        }
        gpu.tex_scale_cache_bytes -= victim->second.bytes;
        gpu.tex_scale_cache.erase(victim);
        ++gpu.tex_scale_evictions;
    }
}

GpuTextureHandle CreateAndUploadUpscaledTexture(SDL_GPUCommandBuffer* cmd, unsigned up_w,
                                                unsigned up_h,
                                                std::span<const std::uint32_t> pixels)
{
    auto& gpu = ActiveGpu();
    const auto bytes = static_cast<Uint32>(pixels.size() * sizeof(std::uint32_t));
    if (!EnsureTexScaleTransfer(bytes))
    {
        return {};
    }
    Uint32 aligned = (gpu.tex_scale_transfer_used + kUploadAlign - 1U) & ~(kUploadAlign - 1U);
    bool cycle = gpu.tex_scale_transfer_cycle;
    if (cycle || aligned + bytes > gpu.tex_scale_transfer_bytes)
    {
        aligned = 0U;
        cycle = true;
    }
    SDL_GPUDevice* dev = gpu.device.get();
    auto* mapped = static_cast<std::uint8_t*>(
        SDL_MapGPUTransferBuffer(dev, gpu.tex_scale_transfer.Get(), cycle));
    if (mapped == nullptr)
    {
        return {};
    }
    std::memcpy(mapped + aligned, pixels.data(), bytes);
    SDL_UnmapGPUTransferBuffer(dev, gpu.tex_scale_transfer.Get());
    gpu.tex_scale_transfer_used = aligned + bytes;
    gpu.tex_scale_transfer_cycle = false;

    const SDL_GPUTextureCreateInfo tex_info{
        .type = SDL_GPU_TEXTURETYPE_2D,
        .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
        .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
        .width = up_w,
        .height = up_h,
        .layer_count_or_depth = 1,
        .num_levels = 1,
        .sample_count = SDL_GPU_SAMPLECOUNT_1,
        .props = 0,
    };
    GpuTextureHandle tex(dev, SDL_CreateGPUTexture(dev, &tex_info));
    if (!tex)
    {
        return {};
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTextureTransferInfo src{gpu.tex_scale_transfer.Get(), aligned, up_w, up_h};
    const SDL_GPUTextureRegion dst{tex.Get(), 0, 0, 0, 0, 0, up_w, up_h, 1};
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    return tex;
}

std::span<std::uint32_t> ResolveMmpxMidScratch(GpuContext& gpu, std::size_t src_pixels)
{
    constexpr std::size_t kScale2xSq = 4U;
    if (gpu.texture_scale != kScale4x ||
        gpu.texture_scale_algo != static_cast<int>(TextureScaleAlgo::Mmpx))
    {
        return {};
    }
    gpu.tex_scale_mid_scratch.resize(src_pixels * kScale2xSq);
    return gpu.tex_scale_mid_scratch;
}

SDL_GPUTexture* BuildUpscaledEntry(SDL_GPUCommandBuffer* cmd, const SampledPageSpec& spec,
                                   const GpuVertex& v, const SDL_Rect& texel_rect,
                                   const TexScaleKey& key, std::uint64_t pinned_clock)
{
    auto& gpu = ActiveGpu();
    ++gpu.tex_scale_misses;
    const std::uint64_t t0 = SDL_GetPerformanceCounter();
    const auto src_pixels =
        static_cast<std::size_t>(texel_rect.w) * static_cast<std::size_t>(texel_rect.h);
    const auto scale_u = static_cast<std::size_t>(gpu.texture_scale);
    const std::size_t dst_pixels = src_pixels * scale_u * scale_u;
    gpu.tex_scale_src_scratch.resize(src_pixels);
    gpu.tex_scale_dst_scratch.resize(dst_pixels);
    const std::span<std::uint32_t> mid_scratch = ResolveMmpxMidScratch(gpu, src_pixels);

    gpu.decode_psx_fn(gpu.rgb24_shadow, spec.page_x, spec.page_y, spec.bpp, v.clut, texel_rect.x,
                      texel_rect.y, texel_rect.w, texel_rect.h, gpu.tex_scale_src_scratch);
    const TexWindowParams twin_params{
        .mask_x = static_cast<std::uint8_t>(v.twin & kByteMask),
        .mask_y = static_cast<std::uint8_t>((v.twin >> kByteShift) & kByteMask),
        .off_x = static_cast<std::uint8_t>((v.twin >> kHalfWordShift) & kByteMask),
        .off_y = static_cast<std::uint8_t>((v.twin >> kTopByteShift) & kByteMask),
        .origin_u = texel_rect.x,
        .origin_v = texel_rect.y,
        .active = spec.has_window,
    };
    gpu.upscale_fn(gpu.tex_scale_src_scratch, texel_rect.w, texel_rect.h, gpu.texture_scale,
                   twin_params, gpu.tex_scale_dst_scratch,
                   static_cast<TextureScaleAlgo>(gpu.texture_scale_algo), mid_scratch);

    const auto entry_bytes = static_cast<std::uint64_t>(dst_pixels) * sizeof(std::uint32_t);
    EvictForBudget(entry_bytes, pinned_clock);
    GpuTextureHandle tex = CreateAndUploadUpscaledTexture(
        cmd, static_cast<unsigned>(texel_rect.w * gpu.texture_scale),
        static_cast<unsigned>(texel_rect.h * gpu.texture_scale), gpu.tex_scale_dst_scratch);
    const std::uint64_t t1 = SDL_GetPerformanceCounter();
    if (gpu.perf_freq > 0U)
    {
        gpu.tex_scale_upload_us +=
            static_cast<double>(t1 - t0) * kMicrosPerSecond / static_cast<double>(gpu.perf_freq);
    }
    if (!tex)
    {
        return nullptr;
    }
    SDL_GPUTexture* raw = tex.Get();
    gpu.tex_scale_cache.emplace(key,
                                TexScaleEntry{std::move(tex), entry_bytes, ++gpu.tex_scale_clock});
    gpu.tex_scale_cache_bytes += entry_bytes;
    return raw;
}

SDL_GPUTexture* ResolveUpscaledTexture(SDL_GPUCommandBuffer* cmd, const GpuVertex& v,
                                       std::uint64_t pinned_clock, SDL_Rect& out_texel_rect)
{
    auto& gpu = ActiveGpu();
    if (gpu.decode_psx_fn == nullptr || gpu.upscale_fn == nullptr || !gpu.rgb24_shadow_valid ||
        gpu.rgb24_shadow.size() != kVramPixels)
    {
        return nullptr;
    }
    SampledPageSpec spec{};
    if (!BuildSampledPageSpec(v, spec))
    {
        return nullptr;
    }
    SDL_Rect region_vram{};
    std::uint64_t tex_hash = 0U;
    std::uint64_t clut_hash = 0U;
    if (!ResolveRegionAndHash(spec, region_vram, tex_hash) ||
        !ComputeClutHash(spec.bpp, v.clut, clut_hash))
    {
        return nullptr;
    }
    out_texel_rect = {(region_vram.x - spec.page_x) * spec.texels_per_word,
                      region_vram.y - spec.page_y, region_vram.w * spec.texels_per_word,
                      region_vram.h};
    const TexScaleKey key{
        .tex_hash = tex_hash,
        .clut_hash = clut_hash,
        .twin = spec.has_window ? v.twin : kDefaultTwin,
        .tex_w = static_cast<std::uint16_t>(out_texel_rect.w),
        .tex_h = static_cast<std::uint16_t>(out_texel_rect.h),
        .bpp = static_cast<std::uint8_t>(spec.bpp),
        .scale = static_cast<std::uint8_t>(gpu.texture_scale),
        .algo = static_cast<std::uint8_t>(gpu.texture_scale_algo),
    };
    if (const auto it = gpu.tex_scale_cache.find(key); it != gpu.tex_scale_cache.end())
    {
        it->second.last_used = ++gpu.tex_scale_clock;
        ++gpu.tex_scale_hits;
        return it->second.texture.Get();
    }
    return BuildUpscaledEntry(cmd, spec, v, out_texel_rect, key, pinned_clock);
}

} // namespace

int NormalizeTextureScale(int scale) noexcept
{
    if (scale <= 1)
    {
        return 0;
    }
    return scale >= kScale4x ? kScale4x : kScale2x;
}

void InvalidateUploadCache(const SDL_Rect& dirty) noexcept
{
    for (VramUploadEntry& entry : ActiveGpu().upload_cache)
    {
        if (entry.valid && RectsIntersect(entry.rect, dirty))
        {
            entry.valid = false;
        }
    }
}

bool LookupUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept
{
    for (VramUploadEntry& entry : ActiveGpu().upload_cache)
    {
        if (entry.valid && entry.hash == hash && entry.rect.x == area.x && entry.rect.y == area.y &&
            entry.rect.w == area.w && entry.rect.h == area.h)
        {
            entry.last_used = ++ActiveGpu().upload_cache_clock;
            return true;
        }
    }
    return false;
}

void RecordUploadCache(const SDL_Rect& area, std::uint64_t hash) noexcept
{
    VramUploadEntry* victim = ActiveGpu().upload_cache.data();
    for (VramUploadEntry& entry : ActiveGpu().upload_cache)
    {
        if (!entry.valid)
        {
            victim = &entry;
            break;
        }
        if (entry.last_used < victim->last_used)
        {
            victim = &entry;
        }
    }
    victim->rect = area;
    victim->hash = hash;
    victim->last_used = ++ActiveGpu().upload_cache_clock;
    victim->valid = true;
}

void ClearUploadCache()
{
    for (VramUploadEntry& entry : ActiveGpu().upload_cache)
    {
        entry.valid = false;
    }
    ActiveGpu().upload_cache_clock = 0U;
}

void MarkShadowTilesValid(const SDL_Rect& rect) noexcept
{
    const SDL_Rect c = ClampToVram(rect);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    const std::uint64_t mask = TileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kTileShift;
    const int r1 = (c.y + c.h - 1) >> kTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        ActiveGpu().shadow_valid_tiles[static_cast<std::size_t>(row)] |= mask;
    }
}

void MarkShadowTilesInvalid(const SDL_Rect& rect) noexcept
{
    const SDL_Rect c = ClampToVram(rect);
    if (c.w <= 0 || c.h <= 0)
    {
        return;
    }
    const std::uint64_t mask = TileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kTileShift;
    const int r1 = (c.y + c.h - 1) >> kTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        ActiveGpu().shadow_valid_tiles[static_cast<std::size_t>(row)] &= ~mask;
    }
}

bool AreShadowTilesValid(const SDL_Rect& rect) noexcept
{
    const SDL_Rect c = ClampToVram(rect);
    if (c.w <= 0 || c.h <= 0)
    {
        return false;
    }
    const std::uint64_t mask = TileRowMask(c.x, c.x + c.w);
    const int r0 = c.y >> kTileShift;
    const int r1 = (c.y + c.h - 1) >> kTileShift;
    for (int row = r0; row <= r1; ++row)
    {
        if ((ActiveGpu().shadow_valid_tiles[static_cast<std::size_t>(row)] & mask) != mask)
        {
            return false;
        }
    }
    return true;
}

void ResetTexScaleTransferCursor() noexcept
{
    ActiveGpu().tex_scale_transfer_used = 0U;
    ActiveGpu().tex_scale_transfer_cycle = true;
}

void ReleaseTexScaleCache()
{
    auto& gpu = ActiveGpu();
    if (gpu.device && (!gpu.tex_scale_cache.empty() || gpu.tex_scale_transfer))
    {
        SubmitCmdAndWait();
        SDL_WaitForGPUIdle(gpu.device.get());
    }
    decltype(gpu.tex_scale_cache){}.swap(gpu.tex_scale_cache);
    gpu.tex_scale_cache_bytes = 0U;
    gpu.tex_scale_clock = 0U;
    gpu.tex_scale_transfer.Reset();
    gpu.tex_scale_transfer_bytes = 0U;
    gpu.tex_scale_transfer_used = 0U;
    gpu.tex_scale_transfer_cycle = true;
    gpu.tex_scale_src_scratch.clear();
    gpu.tex_scale_src_scratch.shrink_to_fit();
    gpu.tex_scale_mid_scratch.clear();
    gpu.tex_scale_mid_scratch.shrink_to_fit();
    gpu.tex_scale_dst_scratch.clear();
    gpu.tex_scale_dst_scratch.shrink_to_fit();
    gpu.batch_tex_runs.clear();
    gpu.batch_tex_runs.shrink_to_fit();
}

namespace
{

constexpr std::uint16_t kInvalidPageKey = 0xFFFFU;

struct PrevRunState
{
    std::uint16_t page = kInvalidPageKey;
    std::uint16_t clut = 0U;
    std::uint32_t twin = 0U;
    SDL_GPUTexture* tex = nullptr;
    SDL_Rect rect{0, 0, 0, 0};
};

bool MatchesPrevRun(const GpuVertex& v, std::uint16_t page_key, const PrevRunState& prev) noexcept
{
    if (prev.tex == nullptr || page_key != prev.page || v.clut != prev.clut || v.twin != prev.twin)
    {
        return false;
    }
    return v.twin != kDefaultTwin ||
           (v.u_min >= prev.rect.x && v.v_min >= prev.rect.y &&
            v.u_max < (prev.rect.x + prev.rect.w) && v.v_max < (prev.rect.y + prev.rect.h));
}

void AppendBatchTexRun(std::size_t index_start, SDL_GPUTexture* tex, const SDL_Rect& rect,
                       int run_scale)
{
    auto& runs = ActiveGpu().batch_tex_runs;
    if (!runs.empty())
    {
        BatchTexRun& last = runs.back();
        if (last.tex == tex && last.scale == run_scale && last.texel_rect.x == rect.x &&
            last.texel_rect.y == rect.y && last.texel_rect.w == rect.w &&
            last.texel_rect.h == rect.h)
        {
            last.index_count += static_cast<std::uint32_t>(kTriIndices);
            return;
        }
    }
    runs.push_back(BatchTexRun{static_cast<std::uint32_t>(index_start),
                               static_cast<std::uint32_t>(kTriIndices), tex, rect, run_scale});
}

bool TexturePolicyApplies(TexturePolicy policy, bool is_poly)
{
    return policy == TexturePolicy::All || (policy == TexturePolicy::PolysOnly && is_poly) ||
           (policy == TexturePolicy::SpritesOnly && !is_poly);
}

} // namespace

void SetTextureUpscaler(DecodePsxFn decode_fn, UpscaleRgbaFn upscale_fn) noexcept
{
    auto& gpu = ActiveGpu();
    gpu.decode_psx_fn = decode_fn;
    gpu.upscale_fn = upscale_fn;
}

void PrepareBatchTexScaleRuns(SDL_GPUCommandBuffer* cmd)
{
    auto& gpu = ActiveGpu();
    gpu.batch_tex_runs.clear();
    const std::uint64_t pinned_clock = gpu.tex_scale_clock;
    PrevRunState prev{};

    for (std::size_t i = 0; i + kTriIndices <= gpu.index_count; i += kTriIndices)
    {
        const GpuVertex& v = gpu.vertices[gpu.indices[i]];
        SDL_GPUTexture* tex = nullptr;
        SDL_Rect rect{0, 0, 0, 0};
        const bool is_poly = (v.tpage & kTpagePolygonBit) != 0U;
        const bool policy_ok = TexturePolicyApplies(gpu.texture_policy, is_poly);
        if ((v.tpage & kTpageNoTextureBit) == 0U && policy_ok)
        {
            const auto page_key = static_cast<std::uint16_t>(v.tpage & kTpagePageMask);
            if (MatchesPrevRun(v, page_key, prev))
            {
                tex = prev.tex;
                rect = prev.rect;
                ++gpu.tex_scale_hits;
            }
            else
            {
                tex = ResolveUpscaledTexture(cmd, v, pinned_clock, rect);
                prev = {page_key, v.clut, v.twin, tex, rect};
            }
        }
        AppendBatchTexRun(i, tex, rect, tex != nullptr ? gpu.texture_scale : 0);
    }
}

} // namespace frontend::gpu_detail
