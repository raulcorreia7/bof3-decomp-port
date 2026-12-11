#include "engine/ui/widgets.h"

#include "core/math.h"
#include "engine/ui/draw_backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/theme.h"
#include "machine/ui_skin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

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
constexpr float kGameRefHeightPx = 360.0F;
constexpr int kMaxGamePixelScale = 4;
constexpr float kGlyphBaseH = 12.0F;
constexpr float kGlyphBaseW = 8.0F;
constexpr float kDefaultGlyphAdv = 6.0F;
constexpr float kNtscRate = 60.0F;
constexpr float kOpenOutlineCutoff = 0.85F;
constexpr float kTileBrightness = 1.0F;
constexpr float kScrimDarkAlpha = 0.82F;
constexpr float kSubBoxDarkAlpha = 0.72F;
constexpr float kPulseMinFrac = 0.35F;
constexpr float kPulseSpanFrac = 0.65F;
constexpr float kChamferPx = 4.0F;
constexpr float kMinThumbFrac = 0.14F;
constexpr float kPulseBorderScale = 1.5F;
constexpr float kSubBoxTileAlpha = 0.88F;
constexpr float kScrollbarBorderAlpha = 0.7F;
constexpr Color4 kGrowBgColor{0.05F, 0.06F, 0.05F, 0.65F};
constexpr Color4 kWindowScrimColor{0.05F, 0.055F, 0.045F, kScrimDarkAlpha};
constexpr Color4 kSubBoxFillColor{0.045F, 0.050F, 0.042F, kSubBoxDarkAlpha};
constexpr Color4 kScrollbarBgColor{0.05F, 0.05F, 0.04F, 0.85F};
constexpr Color4 kSliderTrackBgColor{0.06F, 0.06F, 0.05F, 0.92F};
constexpr Color4 kSliderGoldBotColor{0.68F, 0.56F, 0.22F, 1.0F};
constexpr Color4 kPulseWarmBase{0.45F, 0.42F, 0.25F, 1.0F};

void DrawChamferedOutline(const Canvas& c, const Rect& r, float cut, Color32 col, float thickness)
{
    const float k = std::min({cut, r.W() * kHalf, r.H() * kHalf});
    const std::array<Vec2, 6> pts = {{
        {r.x0 + k, r.y0},
        {r.x1, r.y0},
        {r.x1, r.y1},
        {r.x0, r.y1},
        {r.x0, r.y0 + k},
        {r.x0 + k, r.y0},
    }};
    c.Polyline(pts, col, thickness, false);
}

void DrawTiledTile(const Canvas& c, const Rect& inner, const machine::SkinUvRect& tile, float scale,
                   Color32 tint, TextureHandle tex)
{
    if (inner.Empty() || !tile.Valid())
    {
        return;
    }
    const float tw = static_cast<float>(tile.width) * scale;
    const float th = static_cast<float>(tile.height) * scale;
    c.DrawTiled(tex, inner, {tile.u0, tile.v0}, {tile.u1, tile.v1}, {tw, th}, tint);
}

NineSlice ScaleNineSlice(NineSlice ns, float scale) noexcept
{
    ns.border_l *= scale;
    ns.border_t *= scale;
    ns.border_r *= scale;
    ns.border_b *= scale;
    return ns;
}

void DrawSkinIcon(const Canvas& c, Vec2 pos, const machine::SkinUvRect& uv, int px_scale,
                  TextureHandle tex, float alpha)
{
    if (!uv.Valid())
    {
        return;
    }
    const auto sf = static_cast<float>(std::max(1, px_scale));
    const float x = std::floor(pos.x);
    const float y = std::floor(pos.y);
    c.Image(
        tex,
        {x, y, x + (static_cast<float>(uv.width) * sf), y + (static_cast<float>(uv.height) * sf)},
        {uv.u0, uv.v0}, {uv.u1, uv.v1}, Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha));
}

void DrawOrnateWindowFrame(const Canvas& c, const Rect& rect, const theme::UiTheme& theme,
                           float scale, Color32 tint)
{
    const machine::SkinWindowFrame& wf = theme.window_frame;
    const float cw = static_cast<float>(wf.tl.width) * scale;
    const float ch = static_cast<float>(wf.tl.height) * scale;
    const float ew = static_cast<float>(wf.t.width) * scale;
    const float eh = static_cast<float>(wf.t.height) * scale;
    if (rect.W() < cw * kDouble || rect.H() < ch * kDouble)
    {
        c.DrawNineSlice(theme.skin_tex, rect, ScaleNineSlice(theme.frame, scale), tint);
        return;
    }
    const std::array<std::pair<Rect, const machine::SkinUvRect*>, 4> edges = {{
        {{rect.x0 + cw, rect.y0, rect.x1 - cw, rect.y0 + eh}, &wf.t},
        {{rect.x0 + cw, rect.y1 - eh, rect.x1 - cw, rect.y1}, &wf.b},
        {{rect.x0, rect.y0 + ch, rect.x0 + ew, rect.y1 - ch}, &wf.l},
        {{rect.x1 - ew, rect.y0 + ch, rect.x1, rect.y1 - ch}, &wf.r},
    }};
    for (const auto& [er, uv] : edges)
    {
        DrawTiledTile(c, er, *uv, scale, tint, theme.skin_tex);
    }
    const std::array<std::pair<Rect, const machine::SkinUvRect*>, 4> corners = {{
        {{rect.x0, rect.y0, rect.x0 + cw, rect.y0 + ch}, &wf.tl},
        {{rect.x1 - cw, rect.y0, rect.x1, rect.y0 + ch}, &wf.tr},
        {{rect.x0, rect.y1 - ch, rect.x0 + cw, rect.y1}, &wf.bl},
        {{rect.x1 - cw, rect.y1 - ch, rect.x1, rect.y1}, &wf.br},
    }};
    for (const auto& [cr, uv] : corners)
    {
        c.Image(theme.skin_tex, cr, {uv->u0, uv->v0}, {uv->u1, uv->v1}, tint);
    }
}

void DrawGameTextPass(const Canvas& c, Vec2 pos, int scale, Color32 col, std::string_view text,
                      const theme::UiTheme& theme)
{
    const auto sf = static_cast<float>(scale);
    float x = std::floor(pos.x);
    const float y = std::floor(pos.y);
    const float gh = kGlyphBaseH * sf;
    const float gw = kGlyphBaseW * sf;
    for (const char ch : text)
    {
        const auto code = static_cast<std::size_t>(static_cast<unsigned char>(ch));
        if (code < machine::kSkinAsciiStart ||
            code >= machine::kSkinAsciiStart + machine::kSkinAsciiCount)
        {
            x += kDefaultGlyphAdv * sf;
            continue;
        }
        const machine::SkinGlyph& g = theme.font_ascii[code - machine::kSkinAsciiStart];
        if (ch != ' ' && g.Valid())
        {
            const float gx = x - (static_cast<float>(g.bearing_x) * sf);
            c.Image(theme.skin_tex, {gx, y, gx + gw, y + gh}, {g.uv.u0, g.uv.v0},
                    {g.uv.u1, g.uv.v1}, col);
        }
        x += static_cast<float>(g.advance > 0U ? g.advance
                                               : static_cast<std::uint8_t>(kDefaultGlyphAdv)) *
             sf;
    }
}

}

int GamePixelScale(const Canvas& c) noexcept
{
    const int s = static_cast<int>(std::floor(c.Frame().size.y / kGameRefHeightPx));
    return core::Clamp(s, 1, kMaxGamePixelScale);
}

int GameFontScale(const Canvas& c, float requested_px) noexcept
{
    const int base = GamePixelScale(c);
    if (requested_px <= 0.0F)
    {
        return base;
    }
    const int target = static_cast<int>(std::round(requested_px / kGlyphBaseH));
    return core::Clamp(target, 1, std::max(base, 1));
}

float GamePulseWave(float anim_time_sec) noexcept
{
    constexpr unsigned kHalfMask = 8U;
    constexpr unsigned kStepMask = 6U;
    constexpr unsigned kStepShift = 1U;
    constexpr float kMaxStep = 3.0F;
    const auto frame = static_cast<unsigned>(std::max(0.0F, anim_time_sec) * kNtscRate);
    const unsigned step = ((frame & kHalfMask) != 0U) ? ((frame & kStepMask) >> kStepShift)
                                                      : (((~frame) & kStepMask) >> kStepShift);
    return kPulseMinFrac + (kPulseSpanFrac * (static_cast<float>(step) / kMaxStep));
}

Vec2 MeasureUiText(const Canvas& c, std::string_view text, float size, const theme::UiTheme& theme,
                   bool bold)
{
    if (!theme.HasGameFont())
    {
        return c.Measure(text, size, bold);
    }
    const int scale = GameFontScale(c, size);
    const auto sf = static_cast<float>(scale);
    float w = 0.0F;
    for (const char ch : text)
    {
        const auto code = static_cast<std::size_t>(static_cast<unsigned char>(ch));
        if (code >= machine::kSkinAsciiStart &&
            code < machine::kSkinAsciiStart + machine::kSkinAsciiCount)
        {
            const std::uint8_t adv = theme.font_ascii[code - machine::kSkinAsciiStart].advance;
            w += static_cast<float>(adv > 0U ? adv : static_cast<std::uint8_t>(kDefaultGlyphAdv)) *
                 sf;
        }
        else
        {
            w += kDefaultGlyphAdv * sf;
        }
    }
    return {w, kGlyphBaseH * sf};
}

std::string FitUiText(const Canvas& c, std::string_view text, float size, float max_w,
                      const theme::UiTheme& theme, bool bold)
{
    if (!theme.HasGameFont())
    {
        return c.Fit(text, size, max_w, bold);
    }
    constexpr float kSlack = 0.5F;
    if (MeasureUiText(c, text, size, theme, bold).x <= max_w + kSlack)
    {
        return std::string(text);
    }
    std::string out(text);
    while (!out.empty() && MeasureUiText(c, out + "...", size, theme, bold).x > max_w)
    {
        out.pop_back();
    }
    return out + "...";
}

void DrawUiText(const Canvas& c, Vec2 pos, float size, Color4 col, float alpha,
                std::string_view text, const theme::UiTheme& theme, bool bold, bool lifted)
{
    if (text.empty())
    {
        return;
    }
    if (!theme.HasGameFont())
    {
        c.Text(pos, size, Color(col, alpha), text, bold);
        return;
    }
    const int scale = GameFontScale(c, size);
    if (lifted)
    {
        constexpr Color4 kLiftShadow{0.24F, 0.24F, 0.24F, 0.85F};
        DrawGameTextPass(c, pos, scale, Color(kLiftShadow, alpha), text, theme);
        DrawGameTextPass(c, {pos.x, pos.y - static_cast<float>(scale)}, scale, Color(col, alpha),
                         text, theme);
        return;
    }
    DrawGameTextPass(c, pos, scale, Color(col, alpha), text, theme);
}

void DrawGameWindow(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
                    int style_idx, bool open_anim)
{
    if (rect.Empty())
    {
        return;
    }
    const auto scale = static_cast<float>(GamePixelScale(c));
    if (open_anim && alpha < kOpenOutlineCutoff)
    {
        const float t = core::Clamp(alpha / kOpenOutlineCutoff, 0.1F, 1.0F);
        const float cx = (rect.x0 + rect.x1) * kHalf;
        const float cy = (rect.y0 + rect.y1) * kHalf;
        const float hw = rect.W() * kHalf * t;
        const float hh = rect.H() * kHalf * t;
        const Rect growing{cx - hw, cy - hh, cx + hw, cy + hh};
        constexpr Color4 kGrowOuter{0.55F, 0.55F, 0.55F, 0.95F};
        constexpr Color4 kGrowInner{0.82F, 0.82F, 0.78F, 1.0F};
        c.Fill(growing, Color(kGrowBgColor, alpha));
        c.Border(growing, Color(kGrowOuter, alpha), scale);
        c.Border(growing.Inset(scale), Color(kGrowInner, alpha), scale);
        return;
    }
    const auto st = static_cast<std::size_t>(
        core::Clamp(style_idx, 0, static_cast<int>(machine::kSkinWindowStyleCount) - 1));
    const machine::SkinUvRect& tile =
        theme.panel_tiles[st].Valid() ? theme.panel_tiles[st] : theme.panel_tile;
    const float inset = std::min(scale * 4.0F, std::min(rect.W(), rect.H()) * kHalf);
    const Rect inner = rect.Inset(inset);
    c.Fill(inner, Color(kWindowScrimColor, alpha));
    DrawTiledTile(
        c, inner, tile, scale,
        Color(Color4{kTileBrightness, kTileBrightness, kTileBrightness, kTileBgTintAlpha}, alpha),
        theme.skin_tex);
    const Color32 frame_tint = Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha);
    if (theme.window_frame.Valid())
    {
        DrawOrnateWindowFrame(c, rect, theme, scale, frame_tint);
    }
    else
    {
        c.DrawNineSlice(theme.skin_tex, rect, ScaleNineSlice(theme.frame, scale), frame_tint);
    }
}

void DrawGameSubBox(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
                    bool focused, bool double_border)
{
    if (rect.Empty())
    {
        return;
    }
    const auto scale = static_cast<float>(GamePixelScale(c));
    c.Fill(rect, Color(kSubBoxFillColor, alpha));
    if (theme.HasSkin() && theme.panel_tile.Valid())
    {
        const float tint_v = focused ? 1.0F : 0.78F;
        DrawTiledTile(c, rect.Inset(scale), theme.panel_tile, scale,
                      Color(Color4{tint_v, tint_v, tint_v, kSubBoxTileAlpha}, alpha),
                      theme.skin_tex);
    }
    if (double_border)
    {
        constexpr Color4 kMsgDarkOuter{0.18F, 0.19F, 0.16F, 0.98F};
        constexpr Color4 kMsgOuter{0.58F, 0.59F, 0.56F, 0.98F};
        constexpr Color4 kMsgInner{0.86F, 0.86F, 0.82F, 1.0F};
        c.Border(rect, Color(kMsgDarkOuter, alpha), scale);
        c.Border(rect.Inset(scale), Color(kMsgOuter, alpha), scale);
        c.Border(rect.Inset(scale * kDouble), Color(kMsgInner, alpha), scale);
    }
    else
    {
        constexpr Color4 kBevelHi{0.62F, 0.60F, 0.50F, 0.90F};
        constexpr Color4 kBevelLo{0.24F, 0.24F, 0.20F, 0.95F};
        c.Line({rect.x0, rect.y0}, {rect.x1, rect.y0}, Color(kBevelHi, alpha), scale);
        c.Line({rect.x0, rect.y0}, {rect.x0, rect.y1}, Color(kBevelHi, alpha), scale);
        c.Line({rect.x0, rect.y1}, {rect.x1, rect.y1}, Color(kBevelLo, alpha), scale);
        c.Line({rect.x1, rect.y0}, {rect.x1, rect.y1}, Color(kBevelLo, alpha), scale);
    }
    if (focused)
    {
        const float pulse = GamePulseWave(theme.anim_time_sec);
        const float inv = 1.0F - pulse;
        const Color4 col{(theme.accent.r * pulse) + (inv * kPulseWarmBase.r),
                         (theme.accent.g * pulse) + (inv * kPulseWarmBase.g),
                         (theme.accent.b * pulse) + (inv * kPulseWarmBase.b), 1.0F};
        DrawChamferedOutline(c, rect.Inset(scale * kHalf), kChamferPx * scale, Color(col, alpha),
                             scale * kPulseBorderScale);
    }
}

void DrawUiBox(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
               float radius, bool focused, bool double_border)
{
    if (rect.Empty())
    {
        return;
    }
    if (theme.HasGameStyle())
    {
        DrawGameSubBox(c, rect, theme, alpha, focused, double_border);
        return;
    }
    c.Fill(rect, Color(focused ? theme.card_active : theme.card, alpha), radius);
    c.Border(rect, Color(focused ? theme.accent : theme.border, alpha),
             focused ? c.Px(kFocusBorderPx) : 1.0F, radius);
}

void DrawGameIcon8(const Canvas& c, Vec2 pos, std::size_t icon_id, int px_scale,
                   const theme::UiTheme& theme, float alpha)
{
    if (theme.HasSkin() && icon_id < theme.icons8.size())
    {
        DrawSkinIcon(c, pos, theme.icons8[icon_id], px_scale, theme.skin_tex, alpha);
    }
}

void DrawGameIcon16(const Canvas& c, Vec2 pos, std::size_t icon_id, int px_scale,
                    const theme::UiTheme& theme, float alpha)
{
    if (theme.HasSkin() && icon_id < theme.icons16.size())
    {
        DrawSkinIcon(c, pos, theme.icons16[icon_id], px_scale, theme.skin_tex, alpha);
    }
}

void DrawGameScrollbar(const Canvas& c, const Rect& track, float scroll, float visible_h,
                       float content_h, const theme::UiTheme& theme, float alpha)
{
    if (track.Empty() || content_h <= visible_h + 1.0F)
    {
        return;
    }
    const auto scale = static_cast<float>(GamePixelScale(c));
    c.Fill(track, Color(kScrollbarBgColor, alpha));
    c.Border(track, Color(theme.border, alpha * kScrollbarBorderAlpha), scale);
    const float frac_vis = core::Clamp(visible_h / content_h, kMinThumbFrac, 1.0F);
    const float max_scroll = std::max(1.0F, content_h - visible_h);
    const float frac_pos = core::Clamp(scroll / max_scroll, 0.0F, 1.0F);
    const float thumb_h = std::max(scale * 8.0F, track.H() * frac_vis);
    const float thumb_y = track.y0 + ((track.H() - thumb_h) * frac_pos);
    const Rect thumb{track.x0, thumb_y, track.x1, thumb_y + thumb_h};
    if (theme.HasSkin() && theme.scrollbar_thumb.Valid())
    {
        const machine::SkinUvRect& uv = theme.scrollbar_thumb;
        c.Image(theme.skin_tex, thumb, {uv.u0, uv.v0}, {uv.u1, uv.v1},
                Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha));
    }
    else
    {
        c.Fill(thumb.Inset(scale), Color(theme.accent, alpha));
    }
}

void DrawThemedPanel(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
                     float radius)
{
    if (rect.Empty())
    {
        return;
    }
    if (theme.HasGameStyle())
    {
        DrawGameWindow(c, rect, theme, alpha, 0, false);
        return;
    }
    if (theme.HasSkin())
    {
        const float scale = std::max(1.0F, c.Frame().scale * kFrameBorderScale);
        const Color32 tile_tint = Color(Color4{1.0F, 1.0F, 1.0F, kTileBgTintAlpha}, alpha);
        const Color32 frame_tint = Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha);
        const NineSlice scaled = ScaleNineSlice(theme.frame, scale);
        const float inset =
            std::min(scaled.border_l * kTileInsetFrac, std::min(rect.W(), rect.H()) * kHalf);
        DrawTiledTile(c, rect.Inset(inset), theme.panel_tile, scale, tile_tint, theme.skin_tex);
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
    if (theme.HasGameStyle())
    {
        DrawGameSubBox(c, rect, theme, alpha, true, false);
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
    if (theme.HasGameStyle())
    {
        const auto sf = static_cast<float>(GamePixelScale(c));
        const auto frame = static_cast<unsigned>(std::max(0.0F, theme.anim_time_sec) * kNtscRate);
        constexpr unsigned kBlinkPeriod = 16U;
        constexpr unsigned kBlinkHalf = 8U;
        const bool blink_alt = ((frame % kBlinkPeriod) >= kBlinkHalf) && theme.cursor_alt.Valid();
        const float bob = ((frame % kBlinkPeriod) >= kBlinkHalf) ? -sf : 0.0F;
        const machine::SkinUvRect& uv = blink_alt ? theme.cursor_alt : theme.cursor;
        const float w = static_cast<float>(uv.width) * sf;
        const float h = static_cast<float>(uv.height) * sf;
        const float x1 = std::floor(tip_right_center.x - (sf * 2.0F) + bob);
        const float y0 = std::floor(tip_right_center.y - (h * kHalf));
        c.Image(theme.skin_tex, Rect{x1 - w, y0, x1, y0 + h}, {uv.u0, uv.v0}, {uv.u1, uv.v1},
                Color(Color4{1.0F, 1.0F, 1.0F, 1.0F}, alpha));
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
    if (theme.HasGameStyle())
    {
        const std::size_t sym_idx = dir < 0.0F ? 2U : 3U;
        if (sym_idx < theme.font_symbols.size() && theme.font_symbols[sym_idx].Valid())
        {
            const machine::SkinUvRect& uv = theme.font_symbols[sym_idx];
            const auto sf = static_cast<float>(GameFontScale(c, font));
            const float w = static_cast<float>(uv.width) * sf;
            const float h = static_cast<float>(uv.height) * sf;
            const float x0 = std::floor(((area.x0 + area.x1) * kHalf) - (w * kHalf));
            const float y0 = std::floor(((area.y0 + area.y1) * kHalf) - (h * kHalf));
            const Color4 col = at_edge ? theme.text_muted : theme.accent;
            c.Image(theme.skin_tex, {x0, y0, x0 + w, y0 + h}, {uv.u0, uv.v0}, {uv.u1, uv.v1},
                    Color(col, alpha));
            return;
        }
    }
    const Color32 col = Color(at_edge ? theme.text_muted : theme.accent, alpha);
    const float cx = (area.x0 + area.x1) * kHalf;
    const float cy = (area.y0 + area.y1) * kHalf;
    const float s = font * kArrowSizeFrac;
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
    const float t = core::Clamp(fraction, 0.0F, 1.0F);
    if (theme.HasGameStyle())
    {
        const auto scale = static_cast<float>(GamePixelScale(c));
        c.Fill(track, Color(kSliderTrackBgColor, alpha));
        c.Border(track, Color(theme.border, alpha), scale);
        const Rect inner = track.Inset(scale);
        if (t > 0.0F && !inner.Empty())
        {
            const Rect fill{inner.x0, inner.y0, inner.x0 + (inner.W() * t), inner.y1};
            c.FillMultiColor(fill, Color(theme.accent, alpha), Color(theme.accent, alpha),
                             Color(kSliderGoldBotColor, alpha), Color(kSliderGoldBotColor, alpha));
        }
        return;
    }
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

}
