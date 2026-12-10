#pragma once

#include "engine/ui/canvas.h"
#include "engine/ui/theme.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace engine::ui
{

[[nodiscard]] int GamePixelScale(const Canvas& c) noexcept;
[[nodiscard]] int GameFontScale(const Canvas& c, float requested_px) noexcept;
[[nodiscard]] float GamePulseWave(float anim_time_sec) noexcept;

[[nodiscard]] Vec2 MeasureUiText(const Canvas& c, std::string_view text, float size,
                                 const theme::UiTheme& theme, bool bold = false);
[[nodiscard]] std::string FitUiText(const Canvas& c, std::string_view text, float size, float max_w,
                                    const theme::UiTheme& theme, bool bold = false);
void DrawUiText(const Canvas& c, Vec2 pos, float size, Color4 col, float alpha,
                std::string_view text, const theme::UiTheme& theme, bool bold = false,
                bool lifted = false);

void DrawGameWindow(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
                    int style_idx = 0, bool open_anim = true);
void DrawGameSubBox(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
                    bool focused = false, bool double_border = false);
void DrawUiBox(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
               float radius, bool focused = false, bool double_border = false);
void DrawGameIcon8(const Canvas& c, Vec2 pos, std::size_t icon_id, int px_scale,
                   const theme::UiTheme& theme, float alpha);
void DrawGameIcon16(const Canvas& c, Vec2 pos, std::size_t icon_id, int px_scale,
                    const theme::UiTheme& theme, float alpha);
void DrawGameScrollbar(const Canvas& c, const Rect& track, float scroll, float visible_h,
                       float content_h, const theme::UiTheme& theme, float alpha);

void DrawThemedPanel(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
                     float radius);
void DrawFocusFrame(const Canvas& c, const Rect& rect, const theme::UiTheme& theme, float alpha,
                    float radius, bool focused);
void DrawCursorSprite(const Canvas& c, Vec2 tip_right_center, float font,
                      const theme::UiTheme& theme, float alpha);
void DrawChevron(const Canvas& c, const Rect& area, float dir, bool at_edge, float font,
                 const theme::UiTheme& theme, float alpha);
void DrawSliderTrack(const Canvas& c, const Rect& track, float fraction,
                     const theme::UiTheme& theme, float alpha);
Rect DrawPillBadge(const Canvas& c, Vec2 pos, std::string_view text, float font, Color4 fill,
                   Color4 text_col, float alpha);
float MeasurePillBadge(const Canvas& c, std::string_view text, float font);

}
