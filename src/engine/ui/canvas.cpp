#include "engine/ui/canvas.h"

#include "engine/ui/backend.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace engine::ui
{
namespace
{
constexpr float kHalf = 0.5F;
constexpr float kByteScale = 255.0F;
constexpr float kOutlineFontDiv = 14.0F;
constexpr std::uint8_t kOutlineAlpha = 215U;

std::uint8_t FloatToByte(float v) noexcept
{
    return static_cast<std::uint8_t>((std::clamp(v, 0.0F, 1.0F) * kByteScale) + kHalf);
}

float AnchorX(const Rect& bounds, Anchor anchor, float width, float margin) noexcept
{
    if (anchor == Anchor::TopRight || anchor == Anchor::BottomRight)
    {
        return bounds.x1 - margin - width;
    }
    if (anchor == Anchor::TopCenter || anchor == Anchor::BottomCenter)
    {
        return bounds.x0 + ((bounds.W() - width) * kHalf);
    }
    return bounds.x0 + margin;
}

const Rect* LastOverlap(const Rect& cand, std::span<const Rect> boxes) noexcept
{
    const Rect* hit = nullptr;
    for (const Rect& r : boxes)
    {
        if (cand.Overlaps(r))
        {
            hit = &r;
        }
    }
    return hit;
}
} // namespace

UiFrame MakeFrame(Vec2 size, float dpi, Rect game)
{
    constexpr float kRefHeight = 720.0F;
    constexpr float kMinScale = 0.6F;
    constexpr float kMaxScale = 3.0F;
    constexpr float kFitHeight = 300.0F;
    constexpr float kFitWidth = 480.0F;
    UiFrame f;
    f.size = Vec2(std::max(1.0F, size.x), std::max(1.0F, size.y));
    f.dpi = dpi > 0.0F ? dpi : 1.0F;
    f.game = game;
    const float base = std::clamp(f.size.y / kRefHeight, kMinScale, kMaxScale) * f.dpi;
    f.scale = std::min({base, f.size.y / kFitHeight, f.size.x / kFitWidth});
    return f;
}

Color32 Color(Color4 c, float alpha)
{
    c.a = std::clamp(c.a * alpha, 0.0F, 1.0F);
    return Rgba32(FloatToByte(c.r), FloatToByte(c.g), FloatToByte(c.b), FloatToByte(c.a));
}

InputState Canvas::Input() const
{
    return m_backend->Input();
}

Vec2 Canvas::Measure(std::string_view text, float size, bool bold) const
{
    return m_backend->MeasureText(text, size, bold);
}

std::string Canvas::Fit(std::string_view text, float size, float max_w, bool bold) const
{
    constexpr float kRoundingSlack = 0.5F;
    if (Measure(text, size, bold).x <= max_w + kRoundingSlack)
    {
        return std::string(text);
    }
    std::string out(text);
    while (!out.empty() && Measure(out + "...", size, bold).x > max_w)
    {
        out.pop_back();
    }
    return out + "...";
}

void Canvas::Text(Vec2 pos, float size, Color32 col, std::string_view text, bool bold,
                  bool outline) const
{
    m_backend->SetLayer(m_layer);
    if (outline)
    {
        const float d = std::max(1.0F, std::round(size / kOutlineFontDiv));
        const Color32 shade = Rgba32(0U, 0U, 0U, kOutlineAlpha);
        const std::array<Vec2, 8> offsets = {{
            {-d, 0.0F},
            {d, 0.0F},
            {0.0F, -d},
            {0.0F, d},
            {-d, -d},
            {d, d},
            {-d, d},
            {d, -d},
        }};
        for (const Vec2 o : offsets)
        {
            m_backend->AddText(Vec2(pos.x + o.x, pos.y + o.y), size, shade, text, bold);
        }
    }
    m_backend->AddText(pos, size, col, text, bold);
}

void Canvas::Fill(const Rect& r, Color32 col, float rounding) const
{
    m_backend->SetLayer(m_layer);
    m_backend->AddRectFilled(r, col, rounding);
}

void Canvas::FillMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br, Color32 bl) const
{
    m_backend->SetLayer(m_layer);
    m_backend->AddRectFilledMultiColor(r, tl, tr, br, bl);
}

void Canvas::Border(const Rect& r, Color32 col, float thickness, float rounding) const
{
    m_backend->SetLayer(m_layer);
    m_backend->AddRect(r, col, thickness, rounding);
}

void Canvas::Line(Vec2 a, Vec2 b, Color32 col, float thickness) const
{
    m_backend->SetLayer(m_layer);
    m_backend->AddLine(a, b, col, thickness);
}

void Canvas::TriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col) const
{
    m_backend->SetLayer(m_layer);
    m_backend->AddTriangleFilled(a, b, c, col);
}

void Canvas::CircleFilled(Vec2 center, float radius, Color32 col) const
{
    m_backend->SetLayer(m_layer);
    m_backend->AddCircleFilled(center, radius, col);
}

void Canvas::ConcavePolyFilled(std::span<const Vec2> pts, Color32 col) const
{
    m_backend->SetLayer(m_layer);
    m_backend->AddConcavePolyFilled(pts, col);
}

void Canvas::Polyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed) const
{
    m_backend->SetLayer(m_layer);
    m_backend->AddPolyline(pts, col, thickness, closed);
}

void Canvas::Image(SDL_GPUTexture* texture, const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint) const
{
    m_backend->SetLayer(m_layer);
    m_backend->AddImage(texture, dst, uv0, uv1, tint);
}

void Canvas::Image(TextureHandle texture, const Rect& dst, Vec2 uv0, Vec2 uv1, Color32 tint) const
{
    if (texture == kInvalidTexture || dst.Empty())
    {
        return;
    }
    m_backend->SetLayer(m_layer);
    m_backend->AddTextureQuad(texture, dst, uv0, uv1, tint);
}

void Canvas::DrawNineSlice(TextureHandle texture, const Rect& dst, const NineSlice& ns,
                           Color32 tint) const
{
    if (texture == kInvalidTexture || dst.Empty())
    {
        return;
    }
    const float sx = (ns.border_l + ns.border_r > dst.W() && (ns.border_l + ns.border_r) > 0.0F)
                         ? (dst.W() / (ns.border_l + ns.border_r))
                         : 1.0F;
    const float sy = (ns.border_t + ns.border_b > dst.H() && (ns.border_t + ns.border_b) > 0.0F)
                         ? (dst.H() / (ns.border_t + ns.border_b))
                         : 1.0F;
    constexpr std::size_t kSliceStops = 4U;
    const std::array<float, kSliceStops> xs = {dst.x0, dst.x0 + (ns.border_l * sx),
                                               dst.x1 - (ns.border_r * sx), dst.x1};
    const std::array<float, kSliceStops> ys = {dst.y0, dst.y0 + (ns.border_t * sy),
                                               dst.y1 - (ns.border_b * sy), dst.y1};
    const std::array<float, kSliceStops> us = {ns.uv_min.x, ns.uv_inner_min.x, ns.uv_inner_max.x,
                                               ns.uv_max.x};
    const std::array<float, kSliceStops> vs = {ns.uv_min.y, ns.uv_inner_min.y, ns.uv_inner_max.y,
                                               ns.uv_max.y};
    m_backend->SetLayer(m_layer);
    constexpr std::size_t kGridCells = 3U;
    for (std::size_t row = 0U; row < kGridCells; ++row)
    {
        for (std::size_t col = 0U; col < kGridCells; ++col)
        {
            const Rect cell{xs[col], ys[row], xs[col + 1U], ys[row + 1U]};
            if (!cell.Empty())
            {
                m_backend->AddTextureQuad(texture, cell, {us[col], vs[row]},
                                          {us[col + 1U], vs[row + 1U]}, tint);
            }
        }
    }
}

void Canvas::DrawTiled(TextureHandle texture, const Rect& dst, Vec2 uv0, Vec2 uv1, Vec2 tile_px,
                       Color32 tint) const
{
    if (texture == kInvalidTexture || dst.Empty() || tile_px.x <= 0.0F || tile_px.y <= 0.0F)
    {
        return;
    }
    const int cols = std::max(1, static_cast<int>(std::ceil(dst.W() / tile_px.x)));
    const int rows = std::max(1, static_cast<int>(std::ceil(dst.H() / tile_px.y)));
    m_backend->SetLayer(m_layer);
    m_backend->PushClipRect(dst, true);
    for (int row = 0; row < rows; ++row)
    {
        const float y = dst.y0 + (static_cast<float>(row) * tile_px.y);
        for (int col = 0; col < cols; ++col)
        {
            const float x = dst.x0 + (static_cast<float>(col) * tile_px.x);
            m_backend->AddTextureQuad(texture, {x, y, x + tile_px.x, y + tile_px.y}, uv0, uv1,
                                      tint);
        }
    }
    m_backend->PopClipRect();
}

void Canvas::PushClipRect(const Rect& r, bool intersect) const
{
    m_backend->SetLayer(m_layer);
    m_backend->PushClipRect(r, intersect);
}

void Canvas::PopClipRect() const
{
    m_backend->SetLayer(m_layer);
    m_backend->PopClipRect();
}

void Canvas::Note(ProbeKind kind, std::string_view name, const Rect& r) const
{
    if (m_probe != nullptr)
    {
        m_probe->items.push_back(ProbeItem{kind, std::string(name), r});
    }
}

Rect Placer::Place(Anchor anchor, Vec2 size, float margin, std::span<const Rect> avoid)
{
    const bool top =
        anchor == Anchor::TopLeft || anchor == Anchor::TopRight || anchor == Anchor::TopCenter;
    const float x = AnchorX(m_bounds, anchor, size.x, margin);
    float y = top ? m_bounds.y0 + margin : m_bounds.y1 - margin - size.y;
    for (std::size_t pass = 0; pass <= m_placed.size() + avoid.size(); ++pass)
    {
        const Rect cand{x, y, x + size.x, y + size.y};
        const Rect* hit = LastOverlap(cand, avoid);
        if (hit == nullptr)
        {
            hit = LastOverlap(cand, m_placed);
        }
        if (hit == nullptr)
        {
            if (!cand.Inside(m_bounds))
            {
                return {};
            }
            m_placed.push_back(cand);
            return cand;
        }
        y = top ? hit->y1 + m_gap : hit->y0 - m_gap - size.y;
    }
    return {};
}

std::unique_ptr<IBackend> CreateBackend(BackendKind kind)
{
    return kind == BackendKind::Native ? CreateNativeBackend() : CreateImGuiBackend();
}

void CaptureTextInputEvent(const SDL_Event& event, TextInputEvent& out)
{
    if (event.type == SDL_EVENT_TEXT_INPUT && event.text.text != nullptr)
    {
        out.text += event.text.text;
        return;
    }
    if (event.type != SDL_EVENT_KEY_DOWN)
    {
        return;
    }
    const SDL_Keycode key = event.key.key;
    out.backspace = out.backspace || key == SDLK_BACKSPACE;
    out.enter = out.enter || key == SDLK_RETURN || key == SDLK_KP_ENTER;
    out.escape = out.escape || key == SDLK_ESCAPE;
    out.tab = out.tab || key == SDLK_TAB;
    out.up = out.up || key == SDLK_UP;
    out.down = out.down || key == SDLK_DOWN;
    out.page_up = out.page_up || key == SDLK_PAGEUP;
    out.page_down = out.page_down || key == SDLK_PAGEDOWN;
}

} // namespace engine::ui
