#pragma once

#include <cstdint>
#include <memory>
#include <span>

struct SDL_GPUCommandBuffer;
struct SDL_GPUDevice;
struct SDL_GPURenderPass;
struct SDL_GPUTexture;

namespace frontend
{

struct Ui2dVertex
{
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    std::uint32_t col = 0U;
};

enum class UiTexFilter : std::uint8_t
{
    Linear = 0,
    Nearest = 1,
    PixelArtAA = 2,
};

struct Ui2dDrawCmd
{
    float clip_x0 = 0.0F;
    float clip_y0 = 0.0F;
    float clip_x1 = 0.0F;
    float clip_y1 = 0.0F;
    std::uint32_t elem_count = 0U;
    std::uint32_t idx_offset = 0U;
    std::uint32_t vtx_offset = 0U;
    SDL_GPUTexture* texture = nullptr;
    float tex_w = 0.0F;
    float tex_h = 0.0F;
    UiTexFilter filter = UiTexFilter::Linear;
};

class Ui2dBatcher
{
public:
    Ui2dBatcher();
    ~Ui2dBatcher();

    Ui2dBatcher(const Ui2dBatcher&) = delete;
    Ui2dBatcher& operator=(const Ui2dBatcher&) = delete;

    // color_format is an SDL_GPUTextureFormat value; kept integer here so this
    // public frontend header stays free of SDL3 header includes.
    [[nodiscard]] bool Init(SDL_GPUDevice* device, int color_format);
    void Shutdown();

    [[nodiscard]] SDL_GPUTexture* CreateRgba8Texture(int width, int height);
    void ReleaseTexture(SDL_GPUTexture* tex);
    void UploadTextureRgba8(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* tex, int width, int height,
                            std::span<const std::uint8_t> rgba);

    void Prepare(SDL_GPUCommandBuffer* cmd, std::span<const Ui2dVertex> vertices,
                 std::span<const std::uint32_t> indices);
    void Render(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, float display_w,
                float display_h, float fb_w, float fb_h, std::span<const Ui2dDrawCmd> cmds);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace frontend
