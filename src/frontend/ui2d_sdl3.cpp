#include "frontend/ui2d_sdl3.h"

#include "core/log.h"
#include "core/math.h"
#include "core/raii.h"
#include "frontend/shaders/psx_spv.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>

namespace frontend::gpu_detail
{
SDL_GPUShader* CreateSpvShaderRaw(SDL_GPUDevice* dev, const std::uint8_t* code, std::size_t len,
                                  SDL_GPUShaderStage stage, std::uint32_t samplers,
                                  std::uint32_t uniform_buffers);
SDL_GPUTexture* CreateTexture2D(SDL_GPUDevice* dev, unsigned w, unsigned h,
                                SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage);
}

namespace frontend
{
namespace
{
using ShaderHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUShader, SDL_ReleaseGPUShader>;

constexpr std::uint32_t kInitialVtxBytes = 65536U;
constexpr std::uint32_t kInitialIdxBytes = 32768U;
constexpr std::uint32_t kRgbaBytesPerPixel = 4U;

struct Ui2dUbo
{
    float scale_x = 0.0F;
    float scale_y = 0.0F;
    float trans_x = 0.0F;
    float trans_y = 0.0F;
};

struct Ui2dFragUbo
{
    float tex_w = 0.0F;
    float tex_h = 0.0F;
    float mode = 0.0F;
    float pad = 0.0F;
};

ShaderHandle CreateSpvShader(SDL_GPUDevice* dev, const std::uint8_t* code, std::size_t len,
                             SDL_GPUShaderStage stage, std::uint32_t samplers,
                             std::uint32_t uniform_buffers)
{
    SDL_GPUShader* s =
        frontend::gpu_detail::CreateSpvShaderRaw(dev, code, len, stage, samplers, uniform_buffers);
    return s != nullptr ? ShaderHandle{dev, s} : ShaderHandle{};
}

SDL_GPUColorTargetDescription MakeBlendTarget(SDL_GPUTextureFormat format)
{
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    target.blend_state.enable_blend = true;
    target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    target.blend_state.color_write_mask = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G |
                                          SDL_GPU_COLORCOMPONENT_B | SDL_GPU_COLORCOMPONENT_A;
    return target;
}

SDL_GPUGraphicsPipeline* CreateUiPipeline(SDL_GPUDevice* dev, SDL_GPUShader* vs, SDL_GPUShader* fs,
                                          SDL_GPUTextureFormat format)
{
    const SDL_GPUVertexBufferDescription vb_desc{
        .slot = 0,
        .pitch = sizeof(Ui2dVertex),
        .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
        .instance_step_rate = 0,
    };
    const std::array<SDL_GPUVertexAttribute, 3> attribs = {{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, static_cast<Uint32>(offsetof(Ui2dVertex, x))},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, static_cast<Uint32>(offsetof(Ui2dVertex, u))},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
         static_cast<Uint32>(offsetof(Ui2dVertex, col))},
    }};
    SDL_GPUColorTargetDescription target = MakeBlendTarget(format);
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    info.vertex_input_state.vertex_buffer_descriptions = &vb_desc;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_attributes = attribs.data();
    info.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(attribs.size());
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("ui2d", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
    }
    return pipe;
}

SDL_GPUSampler* CreateSampler(SDL_GPUDevice* dev, SDL_GPUFilter filter)
{
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = filter;
    info.mag_filter = filter;
    info.mipmap_mode = filter == SDL_GPU_FILTER_NEAREST ? SDL_GPU_SAMPLERMIPMAPMODE_NEAREST
                                                        : SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    SDL_GPUSampler* sampler = SDL_CreateGPUSampler(dev, &info);
    if (sampler == nullptr)
    {
        core::Log::Error("ui2d", "SDL_CreateGPUSampler: {}", SDL_GetError());
    }
    return sampler;
}

std::uint32_t GrowCapacity(std::uint32_t current, std::uint32_t needed, std::uint32_t initial)
{
    std::uint32_t cap = std::max(current, initial);
    while (cap < needed)
    {
        cap *= 2U;
    }
    return cap;
}

bool ComputeScissor(const Ui2dDrawCmd& cmd, float scale_x, float scale_y, int max_w, int max_h,
                    SDL_Rect& out)
{
    const int x0 = core::Clamp(static_cast<int>(std::floor(cmd.clip_x0 * scale_x)), 0, max_w);
    const int y0 = core::Clamp(static_cast<int>(std::floor(cmd.clip_y0 * scale_y)), 0, max_h);
    const int x1 = core::Clamp(static_cast<int>(std::ceil(cmd.clip_x1 * scale_x)), 0, max_w);
    const int y1 = core::Clamp(static_cast<int>(std::ceil(cmd.clip_y1 * scale_y)), 0, max_h);
    if (x1 <= x0 || y1 <= y0)
    {
        return false;
    }
    out = SDL_Rect{x0, y0, x1 - x0, y1 - y0};
    return true;
}

bool UsesPixelArtAA(const Ui2dDrawCmd& c)
{
    return c.filter == UiTexFilter::PixelArtAA && c.tex_w > 0.0F && c.tex_h > 0.0F;
}

} // namespace

struct Ui2dBatcher::Impl
{
    using PipelineHandle =
        core::BoundHandle<SDL_GPUDevice, SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;
    using SamplerHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUSampler, SDL_ReleaseGPUSampler>;
    using TextureHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUTexture, SDL_ReleaseGPUTexture>;
    using BufferHandle = core::BoundHandle<SDL_GPUDevice, SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
    using TransferHandle =
        core::BoundHandle<SDL_GPUDevice, SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;

    SDL_GPUDevice* device = nullptr;
    PipelineHandle pipeline;
    SamplerHandle sampler;
    SamplerHandle nearest_sampler;
    TextureHandle white_tex;
    bool white_uploaded = false;
    BufferHandle vbuf;
    BufferHandle ibuf;
    TransferHandle transfer;
    std::uint32_t vbuf_cap = 0U;
    std::uint32_t ibuf_cap = 0U;
    std::uint32_t transfer_cap = 0U;

    bool EnsureGpuBuffer(BufferHandle& buf, std::uint32_t& cap_ref, std::uint32_t bytes,
                         std::uint32_t initial, SDL_GPUBufferUsageFlags usage) const
    {
        if (bytes > cap_ref)
        {
            const std::uint32_t cap = GrowCapacity(cap_ref, bytes, initial);
            const SDL_GPUBufferCreateInfo info{usage, cap, 0};
            buf.Reset(device, SDL_CreateGPUBuffer(device, &info));
            cap_ref = buf ? cap : 0U;
        }
        return static_cast<bool>(buf);
    }

    bool EnsureGeometryBuffers(std::uint32_t vtx_bytes, std::uint32_t idx_bytes)
    {
        const bool ok_v = EnsureGpuBuffer(vbuf, vbuf_cap, vtx_bytes, kInitialVtxBytes,
                                          SDL_GPU_BUFFERUSAGE_VERTEX);
        const bool ok_i =
            EnsureGpuBuffer(ibuf, ibuf_cap, idx_bytes, kInitialIdxBytes, SDL_GPU_BUFFERUSAGE_INDEX);
        const std::uint32_t total = vtx_bytes + idx_bytes;
        if (total > transfer_cap)
        {
            const std::uint32_t cap =
                GrowCapacity(transfer_cap, total, kInitialVtxBytes + kInitialIdxBytes);
            const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, cap, 0};
            transfer.Reset(device, SDL_CreateGPUTransferBuffer(device, &info));
            transfer_cap = transfer ? cap : 0U;
        }
        return ok_v && ok_i && transfer;
    }

    void UploadWhiteTextureIfNeeded(Ui2dBatcher& owner, SDL_GPUCommandBuffer* cmd)
    {
        if (white_uploaded || !white_tex)
        {
            return;
        }
        constexpr std::uint8_t kMaxByte = 255U;
        static constexpr std::array<std::uint8_t, kRgbaBytesPerPixel> kWhitePx = {
            kMaxByte, kMaxByte, kMaxByte, kMaxByte};
        owner.UploadTextureRgba8(cmd, white_tex.Get(), 1, 1, kWhitePx);
        white_uploaded = true;
    }
};

Ui2dBatcher::Ui2dBatcher() : m_impl(std::make_unique<Impl>()) {}

Ui2dBatcher::~Ui2dBatcher()
{
    Shutdown();
}

bool Ui2dBatcher::Init(SDL_GPUDevice* device, int color_format)
{
    Shutdown();
    if (device == nullptr)
    {
        return false;
    }
    m_impl->device = device;
    const ShaderHandle vs =
        CreateSpvShader(device, frontend::kUi2dVertSpv, frontend::kUi2dVertSpvLen,
                        SDL_GPU_SHADERSTAGE_VERTEX, 0, 1);
    const ShaderHandle fs =
        CreateSpvShader(device, frontend::kUi2dFragSpv, frontend::kUi2dFragSpvLen,
                        SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
    if (!vs || !fs)
    {
        Shutdown();
        return false;
    }
    const auto fmt = static_cast<SDL_GPUTextureFormat>(color_format);
    m_impl->pipeline.Reset(device, CreateUiPipeline(device, vs.Get(), fs.Get(), fmt));
    m_impl->sampler.Reset(device, CreateSampler(device, SDL_GPU_FILTER_LINEAR));
    m_impl->nearest_sampler.Reset(device, CreateSampler(device, SDL_GPU_FILTER_NEAREST));
    m_impl->white_tex.Reset(device, CreateRgba8Texture(1, 1));
    m_impl->white_uploaded = false;
    if (!m_impl->pipeline || !m_impl->sampler || !m_impl->nearest_sampler || !m_impl->white_tex)
    {
        Shutdown();
        return false;
    }
    return true;
}

void Ui2dBatcher::Shutdown()
{
    if (m_impl)
    {
        *m_impl = Impl{};
    }
}

SDL_GPUTexture* Ui2dBatcher::CreateRgba8Texture(int width, int height)
{
    if (m_impl->device == nullptr || width <= 0 || height <= 0)
    {
        return nullptr;
    }
    return frontend::gpu_detail::CreateTexture2D(
        m_impl->device, static_cast<unsigned>(width), static_cast<unsigned>(height),
        SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER);
}

void Ui2dBatcher::ReleaseTexture(SDL_GPUTexture* tex)
{
    if (m_impl->device != nullptr && tex != nullptr)
    {
        SDL_ReleaseGPUTexture(m_impl->device, tex);
    }
}

void Ui2dBatcher::UploadTextureRgba8(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* tex, int width,
                                     int height, std::span<const std::uint8_t> rgba)
{
    if (m_impl->device == nullptr || cmd == nullptr || tex == nullptr || width <= 0 || height <= 0)
    {
        return;
    }
    const auto byte_count =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kRgbaBytesPerPixel;
    if (rgba.size() < byte_count)
    {
        return;
    }
    const SDL_GPUTransferBufferCreateInfo tb_info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                                                  static_cast<Uint32>(byte_count), 0};
    const Impl::TransferHandle tb(m_impl->device,
                                  SDL_CreateGPUTransferBuffer(m_impl->device, &tb_info));
    if (!tb)
    {
        return;
    }
    if (void* mapped = SDL_MapGPUTransferBuffer(m_impl->device, tb.Get(), false))
    {
        std::memcpy(mapped, rgba.data(), byte_count);
        SDL_UnmapGPUTransferBuffer(m_impl->device, tb.Get());
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTextureTransferInfo src{tb.Get(), 0, static_cast<Uint32>(width),
                                             static_cast<Uint32>(height)};
        const SDL_GPUTextureRegion dst{
            tex, 0, 0, 0, 0, 0, static_cast<Uint32>(width), static_cast<Uint32>(height), 1};
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        SDL_EndGPUCopyPass(copy);
    }
}

void Ui2dBatcher::Prepare(SDL_GPUCommandBuffer* cmd, std::span<const Ui2dVertex> vertices,
                          std::span<const std::uint32_t> indices)
{
    if (m_impl->device == nullptr || cmd == nullptr)
    {
        return;
    }
    m_impl->UploadWhiteTextureIfNeeded(*this, cmd);
    if (vertices.empty() || indices.empty())
    {
        return;
    }
    const auto vtx_bytes = static_cast<std::uint32_t>(vertices.size() * sizeof(Ui2dVertex));
    const auto idx_bytes = static_cast<std::uint32_t>(indices.size() * sizeof(std::uint32_t));
    if (!m_impl->EnsureGeometryBuffers(vtx_bytes, idx_bytes))
    {
        return;
    }
    if (auto* mapped = static_cast<std::uint8_t*>(
            SDL_MapGPUTransferBuffer(m_impl->device, m_impl->transfer.Get(), true)))
    {
        std::memcpy(mapped, vertices.data(), vtx_bytes);
        std::memcpy(mapped + vtx_bytes, indices.data(), idx_bytes);
        SDL_UnmapGPUTransferBuffer(m_impl->device, m_impl->transfer.Get());
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTransferBufferLocation vsrc{m_impl->transfer.Get(), 0};
        const SDL_GPUBufferRegion vdst{m_impl->vbuf.Get(), 0, vtx_bytes};
        SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, true);
        const SDL_GPUTransferBufferLocation isrc{m_impl->transfer.Get(), vtx_bytes};
        const SDL_GPUBufferRegion idst{m_impl->ibuf.Get(), 0, idx_bytes};
        SDL_UploadToGPUBuffer(copy, &isrc, &idst, true);
        SDL_EndGPUCopyPass(copy);
    }
}

void Ui2dBatcher::Render(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, float display_w,
                         float display_h, float fb_w, float fb_h, std::span<const Ui2dDrawCmd> cmds)
{
    if (!m_impl->pipeline || !m_impl->vbuf || !m_impl->ibuf || cmds.empty() || display_w <= 0.0F ||
        display_h <= 0.0F || fb_w <= 0.0F || fb_h <= 0.0F)
    {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass, m_impl->pipeline.Get());
    const SDL_GPUViewport vp{0.0F, 0.0F, fb_w, fb_h, 0.0F, 1.0F};
    SDL_SetGPUViewport(pass, &vp);
    constexpr float kTwo = 2.0F;
    const Ui2dUbo ubo{kTwo / display_w, -kTwo / display_h, -1.0F, 1.0F};
    SDL_PushGPUVertexUniformData(cmd, 0, &ubo, sizeof(ubo));
    const SDL_GPUBufferBinding vbind{m_impl->vbuf.Get(), 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vbind, 1);
    const SDL_GPUBufferBinding ibind{m_impl->ibuf.Get(), 0};
    SDL_BindGPUIndexBuffer(pass, &ibind, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    const float sx = fb_w / display_w;
    const float sy = fb_h / display_h;
    const int max_w = static_cast<int>(fb_w);
    const int max_h = static_cast<int>(fb_h);
    for (const Ui2dDrawCmd& c : cmds)
    {
        SDL_Rect scissor{};
        if (c.elem_count == 0U || !ComputeScissor(c, sx, sy, max_w, max_h, scissor))
        {
            continue;
        }
        SDL_SetGPUScissor(pass, &scissor);
        SDL_GPUTexture* tex = c.texture != nullptr ? c.texture : m_impl->white_tex.Get();
        SDL_GPUSampler* samp = c.filter == UiTexFilter::Nearest ? m_impl->nearest_sampler.Get()
                                                                : m_impl->sampler.Get();
        const bool pixel_aa = UsesPixelArtAA(c);
        const Ui2dFragUbo fubo{c.tex_w, c.tex_h, pixel_aa ? 1.0F : 0.0F, 0.0F};
        SDL_PushGPUFragmentUniformData(cmd, 0, &fubo, sizeof(fubo));
        const SDL_GPUTextureSamplerBinding sbind{tex, samp};
        SDL_BindGPUFragmentSamplers(pass, 0, &sbind, 1);
        SDL_DrawGPUIndexedPrimitives(pass, c.elem_count, 1, c.idx_offset,
                                     static_cast<Sint32>(c.vtx_offset), 0);
    }
}

} // namespace frontend
