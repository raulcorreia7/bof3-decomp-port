#pragma once

#include "engine/ui/theme.h"
#include <imgui.h>

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ui
{

struct Rect
{
    float x0 = 0.0F;
    float y0 = 0.0F;
    float x1 = 0.0F;
    float y1 = 0.0F;

    [[nodiscard]] float W() const { return x1 - x0; }

    [[nodiscard]] float H() const { return y1 - y0; }

    [[nodiscard]] bool Empty() const { return x1 <= x0 || y1 <= y0; }

    [[nodiscard]] Rect Inset(float d) const { return {x0 + d, y0 + d, x1 - d, y1 - d}; }

    [[nodiscard]] bool Contains(ImVec2 p) const
    {
        return p.x >= x0 && p.x < x1 && p.y >= y0 && p.y < y1;
    }

    [[nodiscard]] bool Overlaps(const Rect& o) const
    {
        return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1;
    }

    [[nodiscard]] bool Inside(const Rect& o) const
    {
        return x0 >= o.x0 && y0 >= o.y0 && x1 <= o.x1 && y1 <= o.y1;
    }

    [[nodiscard]] ImVec2 Min() const { return {x0, y0}; }

    [[nodiscard]] ImVec2 Max() const { return {x1, y1}; }
};

struct UiFrame
{
    ImVec2 size{1280.0F, 720.0F};
    float dpi = 1.0F;
    Rect game{};
    float scale = 1.0F;

    [[nodiscard]] Rect Window() const { return {0.0F, 0.0F, size.x, size.y}; }

    [[nodiscard]] float Px(float v) const { return v * scale; }
};

[[nodiscard]] UiFrame MakeFrame(ImVec2 size, float dpi, Rect game);

enum class ProbeKind : unsigned char
{
    Region,
    Label,
    Value,
};

struct ProbeItem
{
    ProbeKind kind = ProbeKind::Region;
    std::string name;
    Rect rect;
};

struct Probe
{
    std::vector<ProbeItem> items;
};

class Canvas
{
public:
    Canvas(ImDrawList* dl, const UiFrame& frame, const UiFonts& fonts, Probe* probe = nullptr)
        : m_dl(dl), m_frame(frame), m_fonts(fonts), m_probe(probe)
    {
    }

    [[nodiscard]] ImDrawList* Dl() const { return m_dl; }

    [[nodiscard]] const UiFrame& Frame() const { return m_frame; }

    [[nodiscard]] const UiFonts& Fonts() const { return m_fonts; }

    [[nodiscard]] float Px(float v) const { return m_frame.Px(v); }

    [[nodiscard]] ImVec2 Measure(std::string_view text, float size, bool bold = false) const;
    [[nodiscard]] std::string Fit(std::string_view text, float size, float max_w,
                                  bool bold = false) const;

    void Text(ImVec2 pos, float size, ImU32 col, std::string_view text, bool bold = false,
              bool outline = false) const;
    void Fill(const Rect& r, ImU32 col, float rounding = 0.0F) const;
    void Border(const Rect& r, ImU32 col, float thickness, float rounding = 0.0F) const;

    void Note(ProbeKind kind, std::string_view name, const Rect& r) const;

private:
    ImDrawList* m_dl;
    UiFrame m_frame;
    UiFonts m_fonts;
    Probe* m_probe;
};

[[nodiscard]] ImU32 Color(ImVec4 c, float alpha = 1.0F);

enum class Anchor : unsigned char
{
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
    TopCenter,
    BottomCenter,
};

class Placer
{
public:
    explicit Placer(const Rect& bounds, float gap) : m_bounds(bounds), m_gap(gap) {}

    [[nodiscard]] Rect Place(Anchor anchor, ImVec2 size, float margin,
                             std::span<const Rect> avoid = {});

    void Block(const Rect& r) { m_placed.push_back(r); }

private:
    Rect m_bounds;
    float m_gap;
    std::vector<Rect> m_placed;
};

}
