#include "engine/ui/theme.h"

#include "engine/ui/fonts.h"
#include <imgui.h>

#include <array>

namespace engine
{
namespace
{
constexpr float kBaseFontPx = 17.0F;
constexpr float kPromptGlyphOffsetY = 1.0F;

ImFont* AddMergedFont(ImGuiIO& io, const char* base_font_b85)
{
    ImFontConfig base_cfg;
    ImFont* font =
        io.Fonts->AddFontFromMemoryCompressedBase85TTF(base_font_b85, kBaseFontPx, &base_cfg);

    ImFontConfig icon_cfg;
    icon_cfg.MergeMode = true;
    icon_cfg.GlyphOffset = ImVec2(0.0F, kPromptGlyphOffsetY);
    static constexpr std::array<ImWchar, 3> kPromptRanges = {
        glyphs::kPromptRangeStart,
        glyphs::kPromptRangeEnd,
        0U,
    };
    io.Fonts->AddFontFromMemoryCompressedBase85TTF(FontPromptIconsBase85(), kBaseFontPx, &icon_cfg,
                                                   kPromptRanges.data());
    return font;
}
}

UiFonts LoadUiFonts(ImGuiIO& io)
{
    io.Fonts->Clear();
    UiFonts fonts{};
    fonts.regular = AddMergedFont(io, FontInterRegularBase85());
    fonts.semibold = AddMergedFont(io, FontInterSemiBoldBase85());
    io.FontDefault = fonts.regular;
    return fonts;
}

}
