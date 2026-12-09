#pragma once

#include "engine/ui/backend.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

struct SDL_GPUTexture;

namespace engine::ui
{

struct UiFrame
{
    Vec2 size{kDefaultDisplayW, kDefaultDisplayH};
    float dpi = 1.0F;
    Rect game{};
    float scale = 1.0F;

    [[nodiscard]] Rect Window() const { return {0.0F, 0.0F, size.x, size.y}; }

    [[nodiscard]] float Px(float v) const { return v * scale; }
};

[[nodiscard]] UiFrame MakeFrame(Vec2 size, float dpi, Rect game);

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
    Canvas(IBackend* backend, const UiFrame& frame, Probe* probe = nullptr,
           Layer layer = Layer::Foreground)
        : m_backend(backend), m_frame(frame), m_probe(probe), m_layer(layer)
    {
    }

    [[nodiscard]] const UiFrame& Frame() const { return m_frame; }

    [[nodiscard]] float Px(float v) const { return m_frame.Px(v); }

    [[nodiscard]] InputState Input() const;

    [[nodiscard]] Vec2 Measure(std::string_view text, float size, bool bold = false) const;
    [[nodiscard]] std::string Fit(std::string_view text, float size, float max_w,
                                  bool bold = false) const;

    void Text(Vec2 pos, float size, Color32 col, std::string_view text, bool bold = false,
              bool outline = false) const;
    void Fill(const Rect& r, Color32 col, float rounding = 0.0F) const;
    void FillMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br, Color32 bl) const;
    void Border(const Rect& r, Color32 col, float thickness, float rounding = 0.0F) const;
    void Line(Vec2 a, Vec2 b, Color32 col, float thickness = 1.0F) const;
    void TriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col) const;
    void CircleFilled(Vec2 center, float radius, Color32 col) const;
    void ConcavePolyFilled(std::span<const Vec2> pts, Color32 col) const;
    void Polyline(std::span<const Vec2> pts, Color32 col, float thickness,
                  bool closed = false) const;
    void Image(SDL_GPUTexture* texture, const Rect& dst, Vec2 uv0 = {0.0F, 0.0F},
               Vec2 uv1 = {1.0F, 1.0F}, Color32 tint = kWhite) const;
    void Image(TextureHandle texture, const Rect& dst, Vec2 uv0 = {0.0F, 0.0F},
               Vec2 uv1 = {1.0F, 1.0F}, Color32 tint = kWhite) const;
    void DrawNineSlice(TextureHandle texture, const Rect& dst, const NineSlice& ns,
                       Color32 tint = kWhite) const;
    void DrawTiled(TextureHandle texture, const Rect& dst, Vec2 uv0, Vec2 uv1, Vec2 tile_px,
                   Color32 tint = kWhite) const;
    void PushClipRect(const Rect& r, bool intersect = true) const;
    void PopClipRect() const;

    void Note(ProbeKind kind, std::string_view name, const Rect& r) const;

private:
    IBackend* m_backend;
    UiFrame m_frame;
    Probe* m_probe;
    Layer m_layer;
};

[[nodiscard]] Color32 Color(Color4 c, float alpha = 1.0F);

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

    [[nodiscard]] Rect Place(Anchor anchor, Vec2 size, float margin,
                             std::span<const Rect> avoid = {});

    void Block(const Rect& r) { m_placed.push_back(r); }

private:
    Rect m_bounds;
    float m_gap;
    std::vector<Rect> m_placed;
};

} // namespace engine::ui
