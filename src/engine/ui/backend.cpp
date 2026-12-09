#include "engine/ui/backend.h"

#include "engine/ui/font_atlas.h"
#include "frontend/ui2d_sdl3.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::ui
{
namespace
{
constexpr float kHalf = 0.5F;
constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;
constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTessMaxError = 0.3F;
constexpr float kMinRounding = 0.5F;
constexpr float kMiterInvLen2Max = 100.0F;
constexpr float kMinLen2 = 1.0e-12F;
constexpr Color32 kAlphaMask = 0xFF000000U;
constexpr Color32 kRgbMask = 0x00FFFFFFU;
constexpr int kArcTableSize = 48;
constexpr int kArcQuarter = kArcTableSize / 4;
constexpr int kMinAutoSegs = 4;
constexpr int kMaxAutoSegs = 512;
constexpr std::size_t kTriVerts = 3U;
constexpr std::size_t kQuadIndices = 6U;
constexpr std::uint32_t kThickVertsPerPt = 4U;
constexpr std::size_t kThickIndicesPerSeg = 18U;
constexpr std::uint32_t kThinVertsPerPt = 3U;
constexpr std::size_t kThinIndicesPerSeg = 12U;

bool IsTransparent(Color32 col) noexcept
{
    return (col & kAlphaMask) == 0U;
}

float Cross2(Vec2 a, Vec2 b, Vec2 c) noexcept
{
    return ((b.x - a.x) * (c.y - a.y)) - ((b.y - a.y) * (c.x - a.x));
}

float SignedArea2(std::span<const Vec2> pts) noexcept
{
    float area = 0.0F;
    const std::size_t n = pts.size();
    for (std::size_t i = 0U; i < n; ++i)
    {
        const Vec2& a = pts[i];
        const Vec2& b = pts[(i + 1U) % n];
        area += (a.x * b.y) - (b.x * a.y);
    }
    return area;
}

Vec2 EdgeOutwardNormal(Vec2 a, Vec2 b) noexcept
{
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float d2 = (dx * dx) + (dy * dy);
    if (d2 <= kMinLen2)
    {
        return {0.0F, 0.0F};
    }
    const float inv = 1.0F / std::sqrt(d2);
    return {dy * inv, -dx * inv};
}

Vec2 MiterNormal(Vec2 n0, Vec2 n1) noexcept
{
    float mx = (n0.x + n1.x) * kHalf;
    float my = (n0.y + n1.y) * kHalf;
    const float d2 = (mx * mx) + (my * my);
    if (d2 > kMinLen2)
    {
        const float inv = std::min(1.0F / d2, kMiterInvLen2Max);
        mx *= inv;
        my *= inv;
    }
    return {mx, my};
}

int CalcCircleAutoSegmentCount(float radius) noexcept
{
    const float rad = std::ceil(radius);
    if (rad <= kTessMaxError)
    {
        return kMinAutoSegs;
    }
    const float ratio = 1.0F - (std::min(kTessMaxError, rad) / rad);
    const float step = std::acos(std::clamp(ratio, -1.0F, 1.0F));
    if (step <= kMinLen2)
    {
        return kMaxAutoSegs;
    }
    const int raw = static_cast<int>(std::ceil(kPi / step));
    const int even = ((raw + 1) / 2) * 2;
    return std::clamp(even, kMinAutoSegs, kMaxAutoSegs);
}

Vec2 ArcTableSample(int idx) noexcept
{
    const int wrapped = ((idx % kArcTableSize) + kArcTableSize) % kArcTableSize;
    const float a = static_cast<float>(wrapped) / static_cast<float>(kArcTableSize) * kTwoPi;
    return {std::cos(a), std::sin(a)};
}

void AppendArcFast(std::vector<Vec2>& path, Vec2 center, float radius, int min_sample,
                   int max_sample)
{
    if (radius < kMinRounding)
    {
        path.push_back(center);
        return;
    }
    const int auto_segs = CalcCircleAutoSegmentCount(radius);
    int step = std::clamp(kArcTableSize / auto_segs, 1, kArcQuarter);
    const int next_step = step;
    const int range = max_sample - min_sample;
    bool extra_max = false;
    if (step > 1)
    {
        const int overstep = range % step;
        if (overstep > 0)
        {
            extra_max = true;
            if (range > 0)
            {
                step -= (step - overstep) / 2;
            }
        }
    }
    for (int a = min_sample; a <= max_sample; a += step, step = next_step)
    {
        const Vec2 sc = ArcTableSample(a);
        path.emplace_back(center.x + (sc.x * radius), center.y + (sc.y * radius));
    }
    if (extra_max)
    {
        const Vec2 sc = ArcTableSample(max_sample);
        path.emplace_back(center.x + (sc.x * radius), center.y + (sc.y * radius));
    }
}

void BuildRectPath(std::vector<Vec2>& path, Vec2 a, Vec2 b, float rounding)
{
    path.clear();
    float rad = rounding;
    if (rad >= kMinRounding)
    {
        rad = std::min(rad, (std::fabs(b.x - a.x) * kHalf) - 1.0F);
        rad = std::min(rad, (std::fabs(b.y - a.y) * kHalf) - 1.0F);
    }
    if (rad < kMinRounding)
    {
        path.push_back(a);
        path.emplace_back(b.x, a.y);
        path.push_back(b);
        path.emplace_back(a.x, b.y);
        return;
    }
    constexpr int kQ0 = 0;
    constexpr int kQ1 = kArcQuarter;
    constexpr int kQ2 = kArcQuarter * 2;
    constexpr int kQ3 = kArcQuarter * 3;
    constexpr int kQ4 = kArcTableSize;
    AppendArcFast(path, {a.x + rad, a.y + rad}, rad, kQ2, kQ3);
    AppendArcFast(path, {b.x - rad, a.y + rad}, rad, kQ3, kQ4);
    AppendArcFast(path, {b.x - rad, b.y - rad}, rad, kQ0, kQ1);
    AppendArcFast(path, {a.x + rad, b.y - rad}, rad, kQ1, kQ2);
}

bool PointInTriangleCw(Vec2 p, Vec2 a, Vec2 b, Vec2 c) noexcept
{
    return Cross2(a, b, p) >= 0.0F && Cross2(b, c, p) >= 0.0F && Cross2(c, a, p) >= 0.0F;
}

bool IsEar(std::span<const Vec2> pts, std::span<const std::uint32_t> ring, std::size_t idx) noexcept
{
    const std::size_t n = ring.size();
    const std::uint32_t i0 = ring[(idx + n - 1U) % n];
    const std::uint32_t i1 = ring[idx];
    const std::uint32_t i2 = ring[(idx + 1U) % n];
    const Vec2 a = pts[i0];
    const Vec2 b = pts[i1];
    const Vec2 c = pts[i2];
    if (Cross2(a, b, c) <= 0.0F)
    {
        return false;
    }
    for (std::size_t j = 0U; j < n; ++j)
    {
        const std::uint32_t v = ring[j];
        if (v == i0 || v == i1 || v == i2)
        {
            continue;
        }
        if (PointInTriangleCw(pts[v], a, b, c))
        {
            return false;
        }
    }
    return true;
}

void TriangulateCwPolygon(std::span<const Vec2> pts, std::vector<std::uint32_t>& tris)
{
    tris.clear();
    const std::size_t n = pts.size();
    if (n < kTriVerts)
    {
        return;
    }
    std::vector<std::uint32_t> ring(n);
    for (std::size_t i = 0U; i < n; ++i)
    {
        ring[i] = static_cast<std::uint32_t>(i);
    }
    std::size_t guard = n * n;
    while (ring.size() > kTriVerts && guard-- > 0U)
    {
        bool clipped = false;
        for (std::size_t i = 0U; i < ring.size(); ++i)
        {
            if (IsEar(pts, ring, i))
            {
                const std::size_t sz = ring.size();
                tris.push_back(ring[(i + sz - 1U) % sz]);
                tris.push_back(ring[i]);
                tris.push_back(ring[(i + 1U) % sz]);
                ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(i));
                clipped = true;
                break;
            }
        }
        if (!clipped)
        {
            break;
        }
    }
    if (ring.size() == kTriVerts)
    {
        tris.push_back(ring[0]);
        tris.push_back(ring[1]);
        tris.push_back(ring[2]);
    }
}

std::vector<Vec2> ComputePolylineMiters(std::span<const Vec2> pts, bool closed)
{
    const std::size_t n = pts.size();
    std::vector<Vec2> normals(n);
    const std::size_t segs = closed ? n : n - 1U;
    for (std::size_t i = 0U; i < segs; ++i)
    {
        normals[i] = EdgeOutwardNormal(pts[i], pts[(i + 1U) % n]);
    }
    if (!closed)
    {
        normals[n - 1U] = normals[n - 2U];
    }
    std::vector<Vec2> miters(n);
    for (std::size_t i = 0U; i < n; ++i)
    {
        const bool is_end = !closed && (i == 0U || i == n - 1U);
        miters[i] = is_end ? normals[i] : MiterNormal(normals[(i + n - 1U) % n], normals[i]);
    }
    return miters;
}

struct NativeCmd
{
    Rect clip{};
    std::uint32_t elem_count = 0U;
    std::uint32_t idx_offset = 0U;
    SDL_GPUTexture* custom_tex = nullptr;
    TextureHandle managed_tex = kInvalidTexture;
    bool uses_atlas = false;
};

struct ManagedNativeTexture
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
    SDL_GPUTexture* gpu_tex = nullptr;
    bool uploaded = false;
};

struct NativeDrawList
{
    std::vector<DrawVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<NativeCmd> cmds;
    std::vector<Rect> clip_stack;
    Vec2 white_uv{0.0F, 0.0F};

    void Reset(Vec2 display_size, Vec2 white)
    {
        vertices.clear();
        indices.clear();
        cmds.clear();
        clip_stack.clear();
        clip_stack.push_back(Rect{0.0F, 0.0F, display_size.x, display_size.y});
        white_uv = white;
    }

    [[nodiscard]] Rect CurrentClip() const noexcept
    {
        return clip_stack.empty() ? Rect{} : clip_stack.back();
    }

    NativeCmd& AcquireCmd(SDL_GPUTexture* custom_tex, TextureHandle managed_tex = kInvalidTexture,
                          bool uses_atlas = false)
    {
        const Rect clip = CurrentClip();
        if (!cmds.empty())
        {
            NativeCmd& back = cmds.back();
            if (back.custom_tex == custom_tex && back.managed_tex == managed_tex &&
                back.uses_atlas == uses_atlas && back.clip.x0 == clip.x0 &&
                back.clip.y0 == clip.y0 && back.clip.x1 == clip.x1 && back.clip.y1 == clip.y1)
            {
                return back;
            }
        }
        cmds.push_back(NativeCmd{
            .clip = clip,
            .elem_count = 0U,
            .idx_offset = static_cast<std::uint32_t>(indices.size()),
            .custom_tex = custom_tex,
            .managed_tex = managed_tex,
            .uses_atlas = uses_atlas,
        });
        return cmds.back();
    }

    void PushQuad(Vec2 p0, Vec2 p1, Vec2 uv0, Vec2 uv1, Color32 c0, Color32 c1, Color32 c2,
                  Color32 c3, SDL_GPUTexture* custom_tex = nullptr,
                  TextureHandle managed_tex = kInvalidTexture, bool uses_atlas = false)
    {
        NativeCmd& cmd = AcquireCmd(custom_tex, managed_tex, uses_atlas);
        const auto base = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back({p0.x, p0.y, uv0.x, uv0.y, c0});
        vertices.push_back({p1.x, p0.y, uv1.x, uv0.y, c1});
        vertices.push_back({p1.x, p1.y, uv1.x, uv1.y, c2});
        vertices.push_back({p0.x, p1.y, uv0.x, uv1.y, c3});
        const std::array<std::uint32_t, 6> q = {base, base + 1U, base + 2U,
                                                base, base + 2U, base + 3U};
        indices.insert(indices.end(), q.begin(), q.end());
        cmd.elem_count += static_cast<std::uint32_t>(q.size());
    }

    void AddFringePoly(std::span<const Vec2> cw_pts, std::span<const std::uint32_t> inner_tris,
                       Color32 col)
    {
        const std::size_t n = cw_pts.size();
        if (n < kTriVerts || IsTransparent(col))
        {
            return;
        }
        std::vector<Vec2> normals(n);
        for (std::size_t i = 0U; i < n; ++i)
        {
            normals[i] = EdgeOutwardNormal(cw_pts[i], cw_pts[(i + 1U) % n]);
        }
        NativeCmd& cmd = AcquireCmd(nullptr);
        const auto base = static_cast<std::uint32_t>(vertices.size());
        const Color32 col_trans = col & kRgbMask;
        for (std::size_t i = 0U; i < n; ++i)
        {
            const Vec2 dm = MiterNormal(normals[(i + n - 1U) % n], normals[i]);
            const float ox = dm.x * kHalf;
            const float oy = dm.y * kHalf;
            vertices.push_back({cw_pts[i].x - ox, cw_pts[i].y - oy, white_uv.x, white_uv.y, col});
            vertices.push_back(
                {cw_pts[i].x + ox, cw_pts[i].y + oy, white_uv.x, white_uv.y, col_trans});
        }
        for (const std::uint32_t tri_v : inner_tris)
        {
            indices.push_back(base + (tri_v * 2U));
        }
        for (std::size_t i = 0U; i < n; ++i)
        {
            const auto i0 = static_cast<std::uint32_t>(i);
            const auto i1 = static_cast<std::uint32_t>((i + 1U) % n);
            const std::uint32_t in0 = base + (i0 * 2U);
            const std::uint32_t out0 = in0 + 1U;
            const std::uint32_t in1 = base + (i1 * 2U);
            const std::uint32_t out1 = in1 + 1U;
            const std::array<std::uint32_t, kQuadIndices> quad = {in1, in0, out0, out0, out1, in1};
            indices.insert(indices.end(), quad.begin(), quad.end());
        }
        cmd.elem_count += static_cast<std::uint32_t>(inner_tris.size() + (n * kQuadIndices));
    }

    void FillConvexPoly(std::span<const Vec2> cw_pts, Color32 col)
    {
        const std::size_t n = cw_pts.size();
        if (n < kTriVerts || IsTransparent(col))
        {
            return;
        }
        std::vector<std::uint32_t> tris;
        tris.reserve((n - 2U) * kTriVerts);
        for (std::size_t i = 2U; i < n; ++i)
        {
            tris.push_back(0U);
            tris.push_back(static_cast<std::uint32_t>(i - 1U));
            tris.push_back(static_cast<std::uint32_t>(i));
        }
        AddFringePoly(cw_pts, tris, col);
    }

    void StrokeThickPolyline(std::span<const Vec2> pts, std::span<const Vec2> miters,
                             float half_inner, float half_outer, Color32 col, bool closed)
    {
        const std::size_t n = pts.size();
        if (n < 2U)
        {
            return;
        }
        const std::size_t segs = closed ? n : n - 1U;
        NativeCmd& cmd = AcquireCmd(nullptr);
        const auto base = static_cast<std::uint32_t>(vertices.size());
        const Color32 col_trans = col & kRgbMask;
        for (std::size_t i = 0U; i < n; ++i)
        {
            const Vec2& p = pts[i];
            const Vec2& m = miters[i];
            vertices.push_back(
                {p.x + (m.x * half_inner), p.y + (m.y * half_inner), white_uv.x, white_uv.y, col});
            vertices.push_back(
                {p.x - (m.x * half_inner), p.y - (m.y * half_inner), white_uv.x, white_uv.y, col});
            vertices.push_back({p.x + (m.x * half_outer), p.y + (m.y * half_outer), white_uv.x,
                                white_uv.y, col_trans});
            vertices.push_back({p.x - (m.x * half_outer), p.y - (m.y * half_outer), white_uv.x,
                                white_uv.y, col_trans});
        }
        for (std::size_t i = 0U; i < segs; ++i)
        {
            const std::uint32_t a = base + (static_cast<std::uint32_t>(i) * kThickVertsPerPt);
            const std::uint32_t b =
                base + (static_cast<std::uint32_t>((i + 1U) % n) * kThickVertsPerPt);
            const std::array<std::uint32_t, kThickIndicesPerSeg> strip = {
                b + 0U, a + 0U, a + 1U, a + 1U, b + 1U, b + 0U, b + 0U, a + 0U, a + 2U,
                a + 2U, b + 2U, b + 0U, b + 1U, a + 1U, a + 3U, a + 3U, b + 3U, b + 1U,
            };
            indices.insert(indices.end(), strip.begin(), strip.end());
        }
        cmd.elem_count += static_cast<std::uint32_t>(segs * kThickIndicesPerSeg);
    }

    void StrokeThinPolyline(std::span<const Vec2> pts, std::span<const Vec2> miters, Color32 col,
                            bool closed)
    {
        const std::size_t n = pts.size();
        if (n < 2U)
        {
            return;
        }
        const std::size_t segs = closed ? n : n - 1U;
        NativeCmd& cmd = AcquireCmd(nullptr);
        const auto base = static_cast<std::uint32_t>(vertices.size());
        const Color32 col_trans = col & kRgbMask;
        for (std::size_t i = 0U; i < n; ++i)
        {
            const Vec2& p = pts[i];
            const Vec2& m = miters[i];
            vertices.push_back({p.x, p.y, white_uv.x, white_uv.y, col});
            vertices.push_back({p.x + m.x, p.y + m.y, white_uv.x, white_uv.y, col_trans});
            vertices.push_back({p.x - m.x, p.y - m.y, white_uv.x, white_uv.y, col_trans});
        }
        for (std::size_t i = 0U; i < segs; ++i)
        {
            const std::uint32_t a = base + (static_cast<std::uint32_t>(i) * kThinVertsPerPt);
            const std::uint32_t b =
                base + (static_cast<std::uint32_t>((i + 1U) % n) * kThinVertsPerPt);
            const std::array<std::uint32_t, kThinIndicesPerSeg> strip = {
                b + 0U, a + 0U, a + 2U, a + 2U, b + 2U, b + 0U,
                b + 1U, a + 1U, a + 0U, a + 0U, b + 0U, b + 1U,
            };
            indices.insert(indices.end(), strip.begin(), strip.end());
        }
        cmd.elem_count += static_cast<std::uint32_t>(segs * kThinIndicesPerSeg);
    }

    void StrokePolyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed)
    {
        if (pts.size() < 2U || IsTransparent(col))
        {
            return;
        }
        const std::vector<Vec2> miters = ComputePolylineMiters(pts, closed);
        const float thick = std::max(thickness, 1.0F);
        if (thick > 1.0F)
        {
            const float half_inner = (thick - 1.0F) * kHalf;
            StrokeThickPolyline(pts, miters, half_inner, half_inner + 1.0F, col, closed);
        }
        else
        {
            StrokeThinPolyline(pts, miters, col, closed);
        }
    }

    template <typename Pred, typename Fn> void ForEachCmdVertex(Pred&& skip, Fn&& fn)
    {
        for (const NativeCmd& cmd : cmds)
        {
            if (skip(cmd))
            {
                continue;
            }
            for (std::uint32_t i = 0U; i < cmd.elem_count; ++i)
            {
                fn(vertices[indices[cmd.idx_offset + i]]);
            }
        }
    }

    void RescaleAtlasV(float factor)
    {
        ForEachCmdVertex([](const NativeCmd& c)
                         { return c.custom_tex != nullptr || c.managed_tex != kInvalidTexture; },
                         [factor](DrawVertex& v) { v.v *= factor; });
        white_uv.y *= factor;
    }

    void SetWhiteUv(Vec2 uv)
    {
        ForEachCmdVertex([](const NativeCmd& c) { return c.custom_tex != nullptr || c.uses_atlas; },
                         [uv](DrawVertex& v)
                         {
                             v.u = uv.x;
                             v.v = uv.y;
                         });
        white_uv = uv;
    }
};

SDL_GPUTexture*
ResolveNativeGpuTexture(const NativeCmd& c, SDL_GPUTexture* atlas_tex,
                        const std::unordered_map<TextureHandle, ManagedNativeTexture>& textures)
{
    if (c.custom_tex != nullptr)
    {
        return c.custom_tex;
    }
    if (c.managed_tex != kInvalidTexture)
    {
        if (const auto it = textures.find(c.managed_tex); it != textures.end())
        {
            return it->second.gpu_tex;
        }
        return nullptr;
    }
    return c.uses_atlas ? atlas_tex : nullptr;
}

void AppendNativeListToGpu(const NativeDrawList& list, SDL_GPUTexture* atlas_tex,
                           const std::unordered_map<TextureHandle, ManagedNativeTexture>& textures,
                           std::vector<frontend::Ui2dVertex>& verts,
                           std::vector<std::uint32_t>& idxs,
                           std::vector<frontend::Ui2dDrawCmd>& cmds)
{
    const auto base_vtx = static_cast<std::uint32_t>(verts.size());
    const auto base_idx = static_cast<std::uint32_t>(idxs.size());
    verts.reserve(verts.size() + list.vertices.size());
    for (const DrawVertex& v : list.vertices)
    {
        verts.push_back(frontend::Ui2dVertex{v.x, v.y, v.u, v.v, v.col});
    }
    idxs.insert(idxs.end(), list.indices.begin(), list.indices.end());
    for (const NativeCmd& c : list.cmds)
    {
        cmds.push_back(frontend::Ui2dDrawCmd{
            .clip_x0 = c.clip.x0,
            .clip_y0 = c.clip.y0,
            .clip_x1 = c.clip.x1,
            .clip_y1 = c.clip.y1,
            .elem_count = c.elem_count,
            .idx_offset = base_idx + c.idx_offset,
            .vtx_offset = base_vtx,
            .texture = ResolveNativeGpuTexture(c, atlas_tex, textures),
        });
    }
}

int RegisterNativeCaptureTex(
    TextureHandle handle, const std::unordered_map<TextureHandle, ManagedNativeTexture>& textures,
    std::unordered_map<TextureHandle, int>& seen, DrawFrameData& out)
{
    if (const auto sit = seen.find(handle); sit != seen.end())
    {
        return sit->second;
    }
    const auto tit = textures.find(handle);
    if (tit == textures.end() || tit->second.rgba.empty())
    {
        return -1;
    }
    const int idx = static_cast<int>(out.textures.size());
    out.textures.push_back(CpuTextureView{
        .pixels = tit->second.rgba.data(),
        .width = tit->second.width,
        .height = tit->second.height,
        .alpha8 = false,
    });
    seen.emplace(handle, idx);
    return idx;
}

void AppendNativeListToCapture(
    const NativeDrawList& list,
    const std::unordered_map<TextureHandle, ManagedNativeTexture>& textures,
    std::unordered_map<TextureHandle, int>& seen, DrawFrameData& out)
{
    const auto base_vtx = static_cast<std::uint32_t>(out.vertices.size());
    const auto base_idx = static_cast<std::uint32_t>(out.indices.size());
    out.vertices.insert(out.vertices.end(), list.vertices.begin(), list.vertices.end());
    out.indices.insert(out.indices.end(), list.indices.begin(), list.indices.end());
    for (const NativeCmd& c : list.cmds)
    {
        int tex_idx = 0;
        if (c.custom_tex != nullptr)
        {
            tex_idx = -1;
        }
        else if (c.managed_tex != kInvalidTexture)
        {
            tex_idx = RegisterNativeCaptureTex(c.managed_tex, textures, seen, out);
        }
        out.cmds.push_back(DrawCommand{
            .clip = c.clip,
            .elem_count = c.elem_count,
            .idx_offset = base_idx + c.idx_offset,
            .vtx_offset = base_vtx,
            .texture_index = tex_idx,
        });
    }
}

} // namespace

struct Backend::Impl
{
    ~Impl() { Shutdown(); }

    bool InitGpu(SDL_Window* window, SDL_GPUDevice* device, SDL_GPUTextureFormat color_format)
    {
        Shutdown();
        if (!m_batcher.Init(device, color_format))
        {
            Shutdown();
            return false;
        }
        m_window = window;
        m_gpu_mode = true;
        m_ready = true;
        return true;
    }

    bool InitHeadless()
    {
        Shutdown();
        m_gpu_mode = false;
        m_ready = true;
        return true;
    }

    void Shutdown()
    {
        SetTextInputActive(false);
        for (auto& [handle, tex] : m_textures)
        {
            (void)handle;
            m_batcher.ReleaseTexture(tex.gpu_tex);
        }
        m_textures.clear();
        if (m_atlas_tex != nullptr)
        {
            m_batcher.ReleaseTexture(m_atlas_tex);
            m_atlas_tex = nullptr;
        }
        m_atlas_tex_w = 0;
        m_atlas_tex_h = 0;
        m_atlas.Reset();
        m_batcher.Shutdown();
        m_window = nullptr;
        m_gpu_mode = false;
        m_ready = false;
    }

    void ProcessEvent(const SDL_Event& event)
    {
        if (m_text_input_active)
        {
            CaptureTextInputEvent(event, m_text_input);
        }
        if (event.type == SDL_EVENT_MOUSE_MOTION)
        {
            m_mouse_pos = {event.motion.x, event.motion.y};
        }
        else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
        {
            m_mouse_pos = {event.button.x, event.button.y};
            if (event.button.button == SDL_BUTTON_LEFT)
            {
                m_pending_left_click = true;
            }
            else if (event.button.button == SDL_BUTTON_RIGHT)
            {
                m_pending_right_click = true;
            }
        }
        else if (event.type == SDL_EVENT_MOUSE_WHEEL)
        {
            m_pending_wheel += event.wheel.y;
        }
        else if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP)
        {
            UpdateArrowKey(event.key.key, event.type == SDL_EVENT_KEY_DOWN);
        }
        else if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST)
        {
            m_arrow_down.fill(false);
        }
    }

    void BeginFrame(Vec2 display_size)
    {
        if (!m_ready)
        {
            return;
        }
        if (m_gpu_mode && m_window != nullptr)
        {
            int w = 0;
            int h = 0;
            SDL_GetWindowSize(m_window, &w, &h);
            if (w > 0 && h > 0)
            {
                m_display_size = {static_cast<float>(w), static_cast<float>(h)};
            }
        }
        else if (display_size.x > 0.0F && display_size.y > 0.0F)
        {
            m_display_size = display_size;
        }
        m_frame_wheel = m_pending_wheel;
        m_pending_wheel = 0.0F;
        m_frame_left_click = m_pending_left_click;
        m_pending_left_click = false;
        m_frame_right_click = m_pending_right_click;
        m_pending_right_click = false;
        const Vec2 white = m_atlas.Ready() ? m_atlas.WhiteUv() : Vec2{kHalf, kHalf};
        m_bg.Reset(m_display_size, white);
        m_fg.Reset(m_display_size, white);
        m_layer = Layer::Foreground;
    }

    void EndFrame() {}

    void PrepareGpu(SDL_GPUCommandBuffer* cmd)
    {
        if (!m_ready || !m_gpu_mode || cmd == nullptr)
        {
            return;
        }
        SyncAtlasTexture(cmd);
        SyncManagedTextures(cmd);
        m_gpu_verts.clear();
        m_gpu_indices.clear();
        m_gpu_cmds.clear();
        AppendNativeListToGpu(m_bg, m_atlas_tex, m_textures, m_gpu_verts, m_gpu_indices,
                              m_gpu_cmds);
        AppendNativeListToGpu(m_fg, m_atlas_tex, m_textures, m_gpu_verts, m_gpu_indices,
                              m_gpu_cmds);
        m_batcher.Prepare(cmd, m_gpu_verts, m_gpu_indices);
    }

    void RenderGpu(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass)
    {
        if (!m_ready || !m_gpu_mode || cmd == nullptr || pass == nullptr)
        {
            return;
        }
        float fb_w = m_display_size.x;
        float fb_h = m_display_size.y;
        if (m_window != nullptr)
        {
            int px_w = 0;
            int px_h = 0;
            SDL_GetWindowSizeInPixels(m_window, &px_w, &px_h);
            if (px_w > 0 && px_h > 0)
            {
                fb_w = static_cast<float>(px_w);
                fb_h = static_cast<float>(px_h);
            }
        }
        m_batcher.Render(cmd, pass, m_display_size.x, m_display_size.y, fb_w, fb_h, m_gpu_cmds);
    }

    void SetLayer(Layer layer) { m_layer = layer; }

    [[nodiscard]] InputState Input() const
    {
        return InputState{
            .display_size = m_display_size,
            .mouse_pos = m_mouse_pos,
            .mouse_wheel = m_frame_wheel,
            .mouse_left_clicked = m_frame_left_click,
            .mouse_right_clicked = m_frame_right_click,
            .arrow_down = m_arrow_down,
        };
    }

    void SetTextInputActive(bool active)
    {
        if (m_text_input_active == active)
        {
            return;
        }
        m_text_input_active = active;
        if (!active)
        {
            m_text_input = {};
        }
        if (m_window != nullptr)
        {
            if (active)
            {
                SDL_StartTextInput(m_window);
            }
            else
            {
                SDL_StopTextInput(m_window);
            }
        }
    }

    [[nodiscard]] TextInputEvent ConsumeTextInput() { return std::exchange(m_text_input, {}); }

    [[nodiscard]] Vec2 MeasureText(std::string_view text, float size, bool bold) const
    {
        if (text.empty() || size <= 0.0F || !EnsureAtlas())
        {
            return {};
        }
        return m_atlas.MeasureText(text, size, bold);
    }

    [[nodiscard]] DrawFrameData CaptureDrawData()
    {
        DrawFrameData out;
        if (!m_ready)
        {
            return out;
        }
        static constexpr std::array<std::uint8_t, 4> kWhitePixel = {255U, 255U, 255U, 255U};
        out.textures.push_back(m_atlas.Ready() ? m_atlas.TextureView()
                                               : CpuTextureView{kWhitePixel.data(), 1, 1, false});
        std::unordered_map<TextureHandle, int> seen;
        AppendNativeListToCapture(m_bg, m_textures, seen, out);
        AppendNativeListToCapture(m_fg, m_textures, seen, out);
        return out;
    }

    [[nodiscard]] TextureHandle CreateTextureRgba8(int width, int height,
                                                   std::span<const std::uint8_t> rgba)
    {
        constexpr std::size_t kRgbaBytes = 4U;
        const std::size_t expected = static_cast<std::size_t>(std::max(0, width)) *
                                     static_cast<std::size_t>(std::max(0, height)) * kRgbaBytes;
        if (width <= 0 || height <= 0 || rgba.size() < expected)
        {
            return kInvalidTexture;
        }
        const TextureHandle handle = m_next_tex_handle++;
        ManagedNativeTexture tex;
        tex.width = width;
        tex.height = height;
        tex.rgba.assign(rgba.begin(), rgba.begin() + static_cast<std::ptrdiff_t>(expected));
        m_textures.emplace(handle, std::move(tex));
        return handle;
    }

    void DestroyTexture(TextureHandle handle)
    {
        const auto it = m_textures.find(handle);
        if (it == m_textures.end())
        {
            return;
        }
        m_batcher.ReleaseTexture(it->second.gpu_tex);
        m_textures.erase(it);
    }

    void AddRectFilled(const Rect& r, Color32 col, float rounding)
    {
        if (IsTransparent(col) || r.Empty())
        {
            return;
        }
        NativeDrawList& dl = ActiveList();
        if (rounding < kMinRounding)
        {
            dl.PushQuad(r.Min(), r.Max(), dl.white_uv, dl.white_uv, col, col, col, col);
            return;
        }
        BuildRectPath(m_tmp_path, r.Min(), r.Max(), rounding);
        dl.FillConvexPoly(m_tmp_path, col);
    }

    void AddRect(const Rect& r, Color32 col, float thickness, float rounding)
    {
        if (IsTransparent(col))
        {
            return;
        }
        BuildRectPath(m_tmp_path, {r.x0 + kHalf, r.y0 + kHalf}, {r.x1 - kHalf, r.y1 - kHalf},
                      rounding);
        ActiveList().StrokePolyline(m_tmp_path, col, thickness, true);
    }

    void AddRectFilledMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br, Color32 bl)
    {
        if (IsTransparent(tl | tr | br | bl))
        {
            return;
        }
        NativeDrawList& dl = ActiveList();
        dl.PushQuad(r.Min(), r.Max(), dl.white_uv, dl.white_uv, tl, tr, br, bl);
    }

    void AddLine(Vec2 a, Vec2 b, Color32 col, float thickness)
    {
        const std::array<Vec2, 2> pts = {{{a.x + kHalf, a.y + kHalf}, {b.x + kHalf, b.y + kHalf}}};
        ActiveList().StrokePolyline(pts, col, thickness, false);
    }

    void AddTriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col)
    {
        std::array<Vec2, kTriVerts> pts = {{a, b, c}};
        if (Cross2(a, b, c) < 0.0F)
        {
            std::swap(pts[1], pts[2]);
        }
        ActiveList().FillConvexPoly(pts, col);
    }

    void AddCircleFilled(Vec2 center, float radius, Color32 col)
    {
        if (IsTransparent(col) || radius < kMinRounding)
        {
            return;
        }
        m_tmp_path.clear();
        AppendArcFast(m_tmp_path, center, radius, 0, kArcTableSize);
        if (!m_tmp_path.empty())
        {
            m_tmp_path.pop_back();
        }
        ActiveList().FillConvexPoly(m_tmp_path, col);
    }

    void AddConcavePolyFilled(std::span<const Vec2> pts, Color32 col)
    {
        if (pts.size() < kTriVerts || IsTransparent(col))
        {
            return;
        }
        m_tmp_path.assign(pts.begin(), pts.end());
        if (SignedArea2(m_tmp_path) < 0.0F)
        {
            std::ranges::reverse(m_tmp_path);
        }
        TriangulateCwPolygon(m_tmp_path, m_tmp_tris);
        ActiveList().AddFringePoly(m_tmp_path, m_tmp_tris, col);
    }

    void AddPolyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed)
    {
        ActiveList().StrokePolyline(pts, col, thickness, closed);
    }

    void AddText(Vec2 pos, float size, Color32 col, std::string_view text, bool bold)
    {
        if (!m_ready || IsTransparent(col) || size <= 0.0F || text.empty() || !EnsureAtlas())
        {
            return;
        }
        NativeDrawList& dl = ActiveList();
        const float baked_size = FontAtlas::QuantizeSize(size);
        const float scale = size / baked_size;
        const float origin_x = std::trunc(pos.x);
        float x = origin_x;
        float y = std::trunc(pos.y);
        std::size_t idx = 0U;
        while (idx < text.size())
        {
            const char32_t cp = FontAtlas::NextCodepoint(text, idx);
            if (cp == U'\r')
            {
                continue;
            }
            if (cp == U'\n')
            {
                x = origin_x;
                y += size;
                continue;
            }
            EmitGlyph(dl, cp, baked_size, bold, scale, col, x, y);
        }
    }

    void PushTexturedQuad(const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint, SDL_GPUTexture* custom,
                          TextureHandle managed)
    {
        if ((custom == nullptr && managed == kInvalidTexture) || IsTransparent(tint) || dst.Empty())
        {
            return;
        }
        ActiveList().PushQuad(dst.Min(), dst.Max(), uv0, uv1, tint, tint, tint, tint, custom,
                              managed);
    }

    void AddImage(SDL_GPUTexture* texture, const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint)
    {
        PushTexturedQuad(dst, uv0, uv1, tint, texture, kInvalidTexture);
    }

    void AddTextureQuad(TextureHandle handle, const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint)
    {
        PushTexturedQuad(dst, uv0, uv1, tint, nullptr, handle);
    }

    void PushClipRect(const Rect& r, bool intersect)
    {
        NativeDrawList& dl = ActiveList();
        Rect next = r;
        if (intersect && !dl.clip_stack.empty())
        {
            const Rect& cur = dl.clip_stack.back();
            next = Rect{std::max(next.x0, cur.x0), std::max(next.y0, cur.y0),
                        std::min(next.x1, cur.x1), std::min(next.y1, cur.y1)};
        }
        dl.clip_stack.push_back(next);
    }

    void PopClipRect()
    {
        NativeDrawList& dl = ActiveList();
        if (dl.clip_stack.size() > 1U)
        {
            dl.clip_stack.pop_back();
        }
    }

private:
    void EmitGlyph(NativeDrawList& dl, char32_t cp, float baked_size, bool bold, float scale,
                   Color32 col, float& x, float y)
    {
        const std::uint32_t prev_gen = m_atlas.Generation();
        const BakedGlyph* g = m_atlas.GetGlyph(cp, baked_size, bold);
        if (m_atlas.Generation() != prev_gen)
        {
            m_bg.RescaleAtlasV(kHalf);
            m_fg.RescaleAtlasV(kHalf);
        }
        if (g == nullptr)
        {
            return;
        }
        if (g->visible)
        {
            dl.PushQuad({x + (g->x0 * scale), y + (g->y0 * scale)},
                        {x + (g->x1 * scale), y + (g->y1 * scale)}, {g->u0, g->v0}, {g->u1, g->v1},
                        col, col, col, col, nullptr, kInvalidTexture, true);
        }
        x += g->advance_x * scale;
    }

    NativeDrawList& ActiveList() noexcept { return m_layer == Layer::Background ? m_bg : m_fg; }

    void UpdateArrowKey(SDL_Keycode key, bool down) noexcept
    {
        if (key == SDLK_UP)
        {
            m_arrow_down[static_cast<std::size_t>(ArrowKey::Up)] = down;
        }
        else if (key == SDLK_DOWN)
        {
            m_arrow_down[static_cast<std::size_t>(ArrowKey::Down)] = down;
        }
        else if (key == SDLK_LEFT)
        {
            m_arrow_down[static_cast<std::size_t>(ArrowKey::Left)] = down;
        }
        else if (key == SDLK_RIGHT)
        {
            m_arrow_down[static_cast<std::size_t>(ArrowKey::Right)] = down;
        }
    }

    bool EnsureAtlas() const
    {
        if (m_atlas.Ready())
        {
            return true;
        }
        if (!m_atlas.Init())
        {
            return false;
        }
        m_bg.SetWhiteUv(m_atlas.WhiteUv());
        m_fg.SetWhiteUv(m_atlas.WhiteUv());
        return true;
    }

    void SyncAtlasTexture(SDL_GPUCommandBuffer* cmd)
    {
        if (!m_atlas.Ready())
        {
            return;
        }
        if (m_atlas_tex == nullptr || m_atlas_tex_w != m_atlas.Width() ||
            m_atlas_tex_h != m_atlas.Height())
        {
            m_batcher.ReleaseTexture(m_atlas_tex);
            m_atlas_tex = m_batcher.CreateRgba8Texture(m_atlas.Width(), m_atlas.Height());
            m_atlas_tex_w = m_atlas_tex != nullptr ? m_atlas.Width() : 0;
            m_atlas_tex_h = m_atlas_tex != nullptr ? m_atlas.Height() : 0;
        }
        if (m_atlas_tex != nullptr && m_atlas.Dirty())
        {
            m_batcher.UploadTextureRgba8(cmd, m_atlas_tex, m_atlas.Width(), m_atlas.Height(),
                                         m_atlas.Pixels());
            m_atlas.ClearDirty();
        }
    }

    void SyncManagedTextures(SDL_GPUCommandBuffer* cmd)
    {
        for (auto& [handle, tex] : m_textures)
        {
            (void)handle;
            if (tex.uploaded)
            {
                continue;
            }
            if (tex.gpu_tex == nullptr)
            {
                tex.gpu_tex = m_batcher.CreateRgba8Texture(tex.width, tex.height);
            }
            if (tex.gpu_tex != nullptr)
            {
                m_batcher.UploadTextureRgba8(cmd, tex.gpu_tex, tex.width, tex.height, tex.rgba);
                tex.uploaded = true;
            }
        }
    }

    mutable FontAtlas m_atlas;
    frontend::Ui2dBatcher m_batcher;
    SDL_Window* m_window = nullptr;
    SDL_GPUTexture* m_atlas_tex = nullptr;
    int m_atlas_tex_w = 0;
    int m_atlas_tex_h = 0;
    bool m_gpu_mode = false;
    bool m_ready = false;
    Layer m_layer = Layer::Foreground;

    Vec2 m_display_size{kDefaultDisplayW, kDefaultDisplayH};
    Vec2 m_mouse_pos{-1.0F, -1.0F};
    float m_pending_wheel = 0.0F;
    float m_frame_wheel = 0.0F;
    bool m_pending_left_click = false;
    bool m_frame_left_click = false;
    bool m_pending_right_click = false;
    bool m_frame_right_click = false;
    bool m_text_input_active = false;
    TextInputEvent m_text_input;
    decltype(InputState::arrow_down) m_arrow_down{};

    TextureHandle m_next_tex_handle = 1U;
    std::unordered_map<TextureHandle, ManagedNativeTexture> m_textures;

    mutable NativeDrawList m_bg;
    mutable NativeDrawList m_fg;
    std::vector<Vec2> m_tmp_path;
    std::vector<std::uint32_t> m_tmp_tris;
    std::vector<frontend::Ui2dVertex> m_gpu_verts;
    std::vector<std::uint32_t> m_gpu_indices;
    std::vector<frontend::Ui2dDrawCmd> m_gpu_cmds;
};

Backend::Backend() : m_impl(std::make_unique<Impl>()) {}

Backend::~Backend() = default;

bool Backend::InitGpu(SDL_Window* window, SDL_GPUDevice* device, SDL_GPUTextureFormat color_format)
{
    return m_impl->InitGpu(window, device, color_format);
}

bool Backend::InitHeadless()
{
    return m_impl->InitHeadless();
}

void Backend::Shutdown()
{
    m_impl->Shutdown();
}

void Backend::ProcessEvent(const SDL_Event& event)
{
    m_impl->ProcessEvent(event);
}

void Backend::BeginFrame(Vec2 display_size)
{
    m_impl->BeginFrame(display_size);
}

void Backend::EndFrame()
{
    m_impl->EndFrame();
}

void Backend::PrepareGpu(SDL_GPUCommandBuffer* cmd)
{
    m_impl->PrepareGpu(cmd);
}

void Backend::RenderGpu(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass)
{
    m_impl->RenderGpu(cmd, pass);
}

void Backend::SetLayer(Layer layer)
{
    m_impl->SetLayer(layer);
}

InputState Backend::Input() const
{
    return m_impl->Input();
}

void Backend::SetTextInputActive(bool active)
{
    m_impl->SetTextInputActive(active);
}

TextInputEvent Backend::ConsumeTextInput()
{
    return m_impl->ConsumeTextInput();
}

Vec2 Backend::MeasureText(std::string_view text, float size, bool bold) const
{
    return m_impl->MeasureText(text, size, bold);
}

DrawFrameData Backend::CaptureDrawData()
{
    return m_impl->CaptureDrawData();
}

TextureHandle Backend::CreateTextureRgba8(int width, int height, std::span<const std::uint8_t> rgba)
{
    return m_impl->CreateTextureRgba8(width, height, rgba);
}

void Backend::DestroyTexture(TextureHandle handle)
{
    m_impl->DestroyTexture(handle);
}

void Backend::AddRectFilled(const Rect& r, Color32 col, float rounding)
{
    m_impl->AddRectFilled(r, col, rounding);
}

void Backend::AddRect(const Rect& r, Color32 col, float thickness, float rounding)
{
    m_impl->AddRect(r, col, thickness, rounding);
}

void Backend::AddRectFilledMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br, Color32 bl)
{
    m_impl->AddRectFilledMultiColor(r, tl, tr, br, bl);
}

void Backend::AddLine(Vec2 a, Vec2 b, Color32 col, float thickness)
{
    m_impl->AddLine(a, b, col, thickness);
}

void Backend::AddTriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col)
{
    m_impl->AddTriangleFilled(a, b, c, col);
}

void Backend::AddCircleFilled(Vec2 center, float radius, Color32 col)
{
    m_impl->AddCircleFilled(center, radius, col);
}

void Backend::AddConcavePolyFilled(std::span<const Vec2> pts, Color32 col)
{
    m_impl->AddConcavePolyFilled(pts, col);
}

void Backend::AddPolyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed)
{
    m_impl->AddPolyline(pts, col, thickness, closed);
}

void Backend::AddText(Vec2 pos, float size, Color32 col, std::string_view text, bool bold)
{
    m_impl->AddText(pos, size, col, text, bold);
}

void Backend::AddImage(SDL_GPUTexture* texture, const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint)
{
    m_impl->AddImage(texture, dst, uv0, uv1, tint);
}

void Backend::AddTextureQuad(TextureHandle handle, const Rect& dst, Vec2 uv0, Vec2 uv1,
                             Color32 tint)
{
    m_impl->AddTextureQuad(handle, dst, uv0, uv1, tint);
}

void Backend::PushClipRect(const Rect& r, bool intersect)
{
    m_impl->PushClipRect(r, intersect);
}

void Backend::PopClipRect()
{
    m_impl->PopClipRect();
}

} // namespace engine::ui
