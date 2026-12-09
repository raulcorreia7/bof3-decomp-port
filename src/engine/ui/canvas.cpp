#include "engine/ui/canvas.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace engine::ui
{

UiFrame MakeFrame(ImVec2 size, float dpi, Rect game)
{
    constexpr float kRefHeight = 720.0F;
    constexpr float kMinScale = 0.6F;
    constexpr float kMaxScale = 3.0F;
    constexpr float kFitHeight = 300.0F;
    constexpr float kFitWidth = 480.0F;
    UiFrame f;
    f.size = ImVec2(std::max(1.0F, size.x), std::max(1.0F, size.y));
    f.dpi = dpi > 0.0F ? dpi : 1.0F;
    f.game = game;
    const float base = std::clamp(f.size.y / kRefHeight, kMinScale, kMaxScale) * f.dpi;
    f.scale = std::min({base, f.size.y / kFitHeight, f.size.x / kFitWidth});
    return f;
}

ImU32 Color(ImVec4 c, float alpha)
{
    c.w = std::clamp(c.w * alpha, 0.0F, 1.0F);
    return ImGui::ColorConvertFloat4ToU32(c);
}

ImVec2 Canvas::Measure(std::string_view text, float size, bool bold) const
{
    ImFont* font = bold ? m_fonts.semibold : m_fonts.regular;
    return font->CalcTextSizeA(size, FLT_MAX, 0.0F, text.data(), text.data() + text.size());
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

void Canvas::Text(ImVec2 pos, float size, ImU32 col, std::string_view text, bool bold,
                  bool outline) const
{
    ImFont* font = bold ? m_fonts.semibold : m_fonts.regular;
    const char* b = text.data();
    const char* e = text.data() + text.size();
    if (outline)
    {
        const float d = std::max(1.0F, std::round(size / 14.0F));
        const ImU32 shade = IM_COL32(0, 0, 0, 215);
        for (const ImVec2 o : {ImVec2(-d, 0.0F), ImVec2(d, 0.0F), ImVec2(0.0F, -d), ImVec2(0.0F, d),
                               ImVec2(-d, -d), ImVec2(d, d), ImVec2(-d, d), ImVec2(d, -d)})
        {
            m_dl->AddText(font, size, ImVec2(pos.x + o.x, pos.y + o.y), shade, b, e);
        }
    }
    m_dl->AddText(font, size, pos, col, b, e);
}

void Canvas::Fill(const Rect& r, ImU32 col, float rounding) const
{
    m_dl->AddRectFilled(r.Min(), r.Max(), col, rounding);
}

void Canvas::Border(const Rect& r, ImU32 col, float thickness, float rounding) const
{
    m_dl->AddRect(r.Min(), r.Max(), col, rounding, thickness);
}

void Canvas::Note(ProbeKind kind, std::string_view name, const Rect& r) const
{
    if (m_probe != nullptr)
    {
        m_probe->items.push_back(ProbeItem{kind, std::string(name), r});
    }
}

namespace
{
constexpr float kHalf = 0.5F;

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
}

Rect Placer::Place(Anchor anchor, ImVec2 size, float margin, std::span<const Rect> avoid)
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

}
