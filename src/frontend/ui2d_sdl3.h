#pragma once

#include "core/raii.h"
#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <span>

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
};

class Ui2dBatcher
{
public:
    Ui2dBatcher() = default;

    ~Ui2dBatcher() { Shutdown(); }

    Ui2dBatcher(const Ui2dBatcher&) = delete;
    Ui2dBatcher& operator=(const Ui2dBatcher&) = delete;

    [[nodiscard]] bool Init(SDL_GPUDevice* device, SDL_GPUTextureFormat color_format);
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
    using PipelineHandle =
        core::BoundHandle<SDL_GPUDevice, SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;
    using SamplerHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUSampler, SDL_ReleaseGPUSampler>;
    using TextureHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUTexture, SDL_ReleaseGPUTexture>;
    using BufferHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
    using TransferHandle =
        core::BoundHandle<SDL_GPUDevice, SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;

    bool EnsureGeometryBuffers(std::uint32_t vtx_bytes, std::uint32_t idx_bytes);
    void UploadWhiteTextureIfNeeded(SDL_GPUCommandBuffer* cmd);

    SDL_GPUDevice* m_device = nullptr;
    PipelineHandle m_pipeline;
    SamplerHandle m_sampler;
    TextureHandle m_white_tex;
    bool m_white_uploaded = false;
    BufferHandle m_vbuf;
    BufferHandle m_ibuf;
    TransferHandle m_transfer;
    std::uint32_t m_vbuf_cap = 0U;
    std::uint32_t m_ibuf_cap = 0U;
    std::uint32_t m_transfer_cap = 0U;
};

} // namespace frontend
