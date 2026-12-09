#include "engine/ui/widgets.h"

#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/theme.h"

#include <algorithm>
#include <string_view>

namespace engine::ui
{
namespace
{
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kFocusBorderPx = 2.5F;
constexpr float kArrowSizeFrac = 0.28F;
constexpr float kBadgePadXFrac = 0.45F;
constexpr float kBadgePadYFrac = 0.18F;
constexpr float kBadgeRadiusFrac = 0.35F;
constexpr float kTileBgTintAlpha = 0.94F;
constexpr float kFrameBorderScale = 2.0F;
constexpr float kTileInsetFrac = 0.35F;
constexpr float kCursorHeightFrac = 0.95F;
constexpr float kCursorGapFrac = 0.25F;
} // namespace

void DrawThemedPanel(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
                     float radius)
{
    if (rect.Empty())
    {
        return;
    }
    if (theme.HasSkin())
    {
        const float scale = std::max(1.0F, c.Frame().scale * kFrameBorderScale);
        const Color32 tile_tint = Color(Color4{1.0F, 1.0F, 1.0F, kTileBgTintAlpha}, alpha);
        const Color32 frame_tint = Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha);
        NineSlice scaled = theme.frame;
        scaled.border_l *= scale;
        scaled.border_t *= scale;
        scaled.border_r *= scale;
        scaled.border_b *= scale;
        const float inset =
            std::min(scaled.border_l * kTileInsetFrac, std::min(rect.W(), rect.H()) * kHalf);
        const Rect inner = rect.Inset(inset);
        if (!inner.Empty() && theme.panel_tile.Valid())
        {
            const float tile_w = static_cast<float>(theme.panel_tile.width) * scale;
            const float tile_h = static_cast<float>(theme.panel_tile.height) * scale;
            c.DrawTiled(theme.skin_tex, inner, {theme.panel_tile.u0, theme.panel_tile.v0},
                        {theme.panel_tile.u1, theme.panel_tile.v1}, {tile_w, tile_h}, tile_tint);
        }
        c.DrawNineSlice(theme.skin_tex, rect, scaled, frame_tint);
        return;
    }
    c.Fill(rect, Color(theme.backdrop, alpha), radius);
    c.Border(rect, Color(theme.border, alpha), 1.0F, radius);
}

void DrawFocusFrame(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
                    float radius, bool focused)
{
    if (!focused || rect.Empty())
    {
        return;
    }
    const Rect r = rect.Inset(1.0F);
    c.Fill(r, Color(theme.accent_tint, alpha), radius);
    c.Border(r, Color(theme.accent, alpha), c.Px(kFocusBorderPx), radius);
}

void DrawCursorSprite(const Canvas& c, Vec2 tip_right_center, float font,
                      const theme::UiTheme& theme, float alpha)
{
    if (!theme.HasSkin() || !theme.cursor.Valid())
    {
        return;
    }
    const float h = font * kCursorHeightFrac;
    const float w =
        h * static_cast<float>(theme.cursor.width) / static_cast<float>(theme.cursor.height);
    const float x1 = tip_right_center.x - (font * kCursorGapFrac);
    const float y0 = tip_right_center.y - (h * kHalf);
    c.Image(theme.skin_tex, Rect{x1 - w, y0, x1, y0 + h}, {theme.cursor.u0, theme.cursor.v0},
            {theme.cursor.u1, theme.cursor.v1}, Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha));
}

void DrawChevron(const Canvas& c, const Rect& area, float dir, bool at_edge, float font,
                 const theme::UiTheme& theme, float alpha)
{
    const Color32 col = Color(at_edge ? theme.text_muted : theme.accent, alpha);
    const float cx = (area.x0 + area.x1) * kHalf;
    const float cy = (area.y0 + area.y1) * kHalf;
    const float s = font * kArrowSizeFrac;
    // Emit both left and right triangles in consistent CW screen-space winding.
    if (dir < 0.0F)
    {
        c.TriangleFilled({cx - s, cy}, {cx + s, cy - s}, {cx + s, cy + s}, col);
    }
    else
    {
        c.TriangleFilled({cx + s, cy}, {cx - s, cy + s}, {cx - s, cy - s}, col);
    }
}

void DrawSliderTrack(const Canvas& c, const Rect& track, float fraction,
                     const theme::UiTheme& theme, float alpha)
{
    if (track.Empty())
    {
        return;
    }
    const float t = std::clamp(fraction, 0.0F, 1.0F);
    const float radius = track.H() * kHalf;
    c.Fill(track, Color(theme.border, alpha), radius);
    if (t > 0.0F)
    {
        c.Fill(Rect{track.x0, track.y0, track.x0 + (track.W() * t), track.y1},
               Color(theme.accent, alpha), radius);
    }
}

float MeasurePillBadge(const Canvas& c, std::string_view text, float font)
{
    const float pad_x = font * kBadgePadXFrac;
    return c.Measure(text, font, true).x + (kDouble * pad_x);
}

Rect DrawPillBadge(const Canvas& c, Vec2 pos, std::string_view text, float font, Color4 fill,
                   Color4 text_col, float alpha)
{
    const Vec2 sz = c.Measure(text, font, true);
    const float pad_x = font * kBadgePadXFrac;
    const float pad_y = font * kBadgePadYFrac;
    const Rect r{pos.x, pos.y, pos.x + sz.x + (kDouble * pad_x), pos.y + sz.y + (kDouble * pad_y)};
    c.Fill(r, Color(fill, alpha), font * kBadgeRadiusFrac);
    c.Text({r.x0 + pad_x, r.y0 + pad_y}, font, Color(text_col, alpha), text, true);
    return r;
}

} // namespace engine::ui
