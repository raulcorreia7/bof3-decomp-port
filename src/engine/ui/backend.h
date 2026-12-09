#pragma once

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;
union SDL_Event;

namespace engine::ui
{

struct Vec2
{
    float x = 0.0F;
    float y = 0.0F;

    constexpr Vec2() = default;

    constexpr Vec2(float px, float py) : x(px), y(py) {}
};

struct Color4
{
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
    float a = 0.0F;

    constexpr Color4() = default;

    constexpr Color4(float pr, float pg, float pb, float pa) : r(pr), g(pg), b(pb), a(pa) {}
};

using Color32 = std::uint32_t;

[[nodiscard]] constexpr Color32 Rgba32(std::uint8_t r, std::uint8_t g, std::uint8_t b,
                                       std::uint8_t a) noexcept
{
    constexpr unsigned kShiftG = 8U;
    constexpr unsigned kShiftB = 16U;
    constexpr unsigned kShiftA = 24U;
    return static_cast<Color32>(r) | (static_cast<Color32>(g) << kShiftG) |
           (static_cast<Color32>(b) << kShiftB) | (static_cast<Color32>(a) << kShiftA);
}

inline constexpr std::uint8_t kFullByte = 255U;
inline constexpr Color32 kWhite = Rgba32(kFullByte, kFullByte, kFullByte, kFullByte);

using TextureHandle = std::uint64_t;
inline constexpr TextureHandle kInvalidTexture = 0U;

struct NineSlice
{
    Vec2 uv_min{};
    Vec2 uv_max{};
    Vec2 uv_inner_min{};
    Vec2 uv_inner_max{};
    float border_l = 0.0F;
    float border_t = 0.0F;
    float border_r = 0.0F;
    float border_b = 0.0F;
};

struct TextInputEvent
{
    std::string text;
    bool backspace = false;
    bool enter = false;
    bool escape = false;
    bool tab = false;
    bool up = false;
    bool down = false;
    bool page_up = false;
    bool page_down = false;
};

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

    [[nodiscard]] bool Contains(Vec2 p) const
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

    [[nodiscard]] Vec2 Min() const { return {x0, y0}; }

    [[nodiscard]] Vec2 Max() const { return {x1, y1}; }
};

enum class Layer : std::uint8_t
{
    Foreground = 0,
    Background = 1,
};

enum class ArrowKey : std::uint8_t
{
    Up = 0,
    Down = 1,
    Left = 2,
    Right = 3,
};

inline constexpr float kDefaultDisplayW = 1280.0F;
inline constexpr float kDefaultDisplayH = 720.0F;

struct InputState
{
    Vec2 display_size{kDefaultDisplayW, kDefaultDisplayH};
    Vec2 mouse_pos{-1.0F, -1.0F};
    float mouse_wheel = 0.0F;
    bool mouse_left_clicked = false;
    bool mouse_right_clicked = false;
    std::array<bool, 4> arrow_down{};
};

struct DrawVertex
{
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    Color32 col = 0U;
};

struct CpuTextureView
{
    const std::uint8_t* pixels = nullptr;
    int width = 0;
    int height = 0;
    bool alpha8 = false;
};

struct DrawCommand
{
    Rect clip{};
    std::uint32_t elem_count = 0U;
    std::uint32_t idx_offset = 0U;
    std::uint32_t vtx_offset = 0U;
    int texture_index = -1;
};

struct DrawFrameData
{
    std::vector<CpuTextureView> textures;
    std::vector<DrawVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<DrawCommand> cmds;
};

enum class BackendKind : std::uint8_t
{
    ImGui = 0,
    Native = 1,
};

class IBackend
{
public:
    virtual ~IBackend() = default;

    virtual bool InitGpu(SDL_Window* window, SDL_GPUDevice* device,
                         SDL_GPUTextureFormat color_format) = 0;
    virtual bool InitHeadless() = 0;
    virtual void Shutdown() = 0;

    virtual void ProcessEvent(const SDL_Event& event) = 0;
    virtual void BeginFrame(Vec2 display_size) = 0;
    virtual void EndFrame() = 0;
    virtual void PrepareGpu(SDL_GPUCommandBuffer* cmd) = 0;
    virtual void RenderGpu(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass) = 0;

    virtual void SetLayer(Layer layer) = 0;
    [[nodiscard]] virtual InputState Input() const = 0;
    virtual void SetTextInputActive(bool active) = 0;
    [[nodiscard]] virtual TextInputEvent ConsumeTextInput() = 0;
    [[nodiscard]] virtual Vec2 MeasureText(std::string_view text, float size, bool bold) const = 0;
    [[nodiscard]] virtual DrawFrameData CaptureDrawData() = 0;

    [[nodiscard]] virtual TextureHandle CreateTextureRgba8(int width, int height,
                                                           std::span<const std::uint8_t> rgba) = 0;
    virtual void DestroyTexture(TextureHandle handle) = 0;

    virtual void AddRectFilled(const Rect& r, Color32 col, float rounding) = 0;
    virtual void AddRect(const Rect& r, Color32 col, float thickness, float rounding) = 0;
    virtual void AddRectFilledMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br,
                                         Color32 bl) = 0;
    virtual void AddLine(Vec2 a, Vec2 b, Color32 col, float thickness) = 0;
    virtual void AddTriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col) = 0;
    virtual void AddCircleFilled(Vec2 center, float radius, Color32 col) = 0;
    virtual void AddConcavePolyFilled(std::span<const Vec2> pts, Color32 col) = 0;
    virtual void AddPolyline(std::span<const Vec2> pts, Color32 col, float thickness,
                             bool closed) = 0;
    virtual void AddText(Vec2 pos, float size, Color32 col, std::string_view text, bool bold) = 0;
    virtual void AddImage(SDL_GPUTexture* texture, const Rect& dst, Vec2 uv0, Vec2 uv1,
                          Color32 tint) = 0;
    virtual void AddTextureQuad(TextureHandle handle, const Rect& dst, Vec2 uv0, Vec2 uv1,
                                Color32 tint) = 0;
    virtual void PushClipRect(const Rect& r, bool intersect) = 0;
    virtual void PopClipRect() = 0;
};

[[nodiscard]] std::unique_ptr<IBackend> CreateImGuiBackend();
[[nodiscard]] std::unique_ptr<IBackend> CreateNativeBackend();
[[nodiscard]] std::unique_ptr<IBackend> CreateBackend(BackendKind kind);
void CaptureTextInputEvent(const SDL_Event& event, TextInputEvent& out);

} // namespace engine::ui
