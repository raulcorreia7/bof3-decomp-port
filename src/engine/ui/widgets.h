#pragma once

#include "engine/ui/canvas.h"
#include "engine/ui/theme.h"

#include <string_view>

namespace engine::ui
{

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

} // namespace engine::ui
