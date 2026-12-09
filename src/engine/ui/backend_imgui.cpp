#include "engine/ui/backend.h"
#include "engine/ui/fonts.h"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_keyboard.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::ui
{
namespace
{
constexpr float kBaseFontPx = 17.0F;
constexpr float kPromptGlyphOffsetY = 1.0F;

ImVec2 ToIm(Vec2 v) noexcept
{
    return {v.x, v.y};
}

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

void UploadHeadlessTextures()
{
    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures)
    {
        if (tex->Status != ImTextureStatus_OK && tex->Status != ImTextureStatus_Destroyed)
        {
            tex->SetTexID(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(tex)));
            tex->SetStatus(ImTextureStatus_OK);
        }
    }
}

int RegisterTexture(std::unordered_map<const ImTextureData*, int>& seen, DrawFrameData& out,
                    const ImTextureData* tex)
{
    if (tex == nullptr || tex->Pixels == nullptr)
    {
        return -1;
    }
    if (const auto it = seen.find(tex); it != seen.end())
    {
        return it->second;
    }
    const int idx = static_cast<int>(out.textures.size());
    out.textures.push_back(CpuTextureView{
        .pixels = static_cast<const std::uint8_t*>(tex->Pixels),
        .width = tex->Width,
        .height = tex->Height,
        .alpha8 = tex->Format == ImTextureFormat_Alpha8,
    });
    seen.emplace(tex, idx);
    return idx;
}

void AppendDrawList(const ImDrawList* list, std::unordered_map<const ImTextureData*, int>& seen,
                    DrawFrameData& out)
{
    const auto base_vtx = static_cast<std::uint32_t>(out.vertices.size());
    const auto base_idx = static_cast<std::uint32_t>(out.indices.size());
    out.vertices.reserve(out.vertices.size() + static_cast<std::size_t>(list->VtxBuffer.Size));
    for (const ImDrawVert& v : list->VtxBuffer)
    {
        out.vertices.push_back(DrawVertex{v.pos.x, v.pos.y, v.uv.x, v.uv.y, v.col});
    }
    out.indices.reserve(out.indices.size() + static_cast<std::size_t>(list->IdxBuffer.Size));
    for (const ImDrawIdx idx : list->IdxBuffer)
    {
        out.indices.push_back(static_cast<std::uint32_t>(idx));
    }
    for (const ImDrawCmd& cmd : list->CmdBuffer)
    {
        const auto* tex =
            reinterpret_cast<const ImTextureData*>(static_cast<std::uintptr_t>(cmd.GetTexID()));
        out.cmds.push_back(DrawCommand{
            .clip = Rect{cmd.ClipRect.x, cmd.ClipRect.y, cmd.ClipRect.z, cmd.ClipRect.w},
            .elem_count = cmd.ElemCount,
            .idx_offset = base_idx + cmd.IdxOffset,
            .vtx_offset = base_vtx + cmd.VtxOffset,
            .texture_index = RegisterTexture(seen, out, tex),
        });
    }
}

struct ManagedImGuiTexture
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
    ImTextureData im_tex;
    SDL_GPUTexture* gpu_tex = nullptr;
    bool uploaded = false;
};

SDL_GPUTexture* UploadImGuiGpuTexture(SDL_GPUDevice* device, SDL_GPUCommandBuffer* cmd, int width,
                                      int height, std::span<const std::uint8_t> rgba)
{
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = static_cast<std::uint32_t>(width);
    info.height = static_cast<std::uint32_t>(height);
    info.layer_count_or_depth = 1U;
    info.num_levels = 1U;
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(device, &info);
    if (tex == nullptr)
    {
        return nullptr;
    }
    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = static_cast<std::uint32_t>(rgba.size());
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device, &tb_info);
    if (tb == nullptr)
    {
        SDL_ReleaseGPUTexture(device, tex);
        return nullptr;
    }
    if (void* mapped = SDL_MapGPUTransferBuffer(device, tb, false))
    {
        std::memcpy(mapped, rgba.data(), rgba.size());
        SDL_UnmapGPUTransferBuffer(device, tb);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        SDL_GPUTextureRegion dst{};
        dst.texture = tex;
        dst.w = static_cast<std::uint32_t>(width);
        dst.h = static_cast<std::uint32_t>(height);
        dst.d = 1U;
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
        SDL_EndGPUCopyPass(copy);
    }
    SDL_ReleaseGPUTransferBuffer(device, tb);
    return tex;
}

class CImGuiBackend final : public IBackend
{
public:
    ~CImGuiBackend() override { Shutdown(); }

    bool InitGpu(SDL_Window* window, SDL_GPUDevice* device,
                 SDL_GPUTextureFormat color_format) override
    {
        Shutdown();
        IMGUI_CHECKVERSION();
        m_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(m_ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        LoadFonts(io);
        ImGui_ImplSDL3_InitForSDLGPU(window);
        ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, nullptr, 0);
        ImGui_ImplSDLGPU3_InitInfo info{};
        info.Device = device;
        info.ColorTargetFormat = color_format;
        info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
        if (!ImGui_ImplSDLGPU3_Init(&info))
        {
            ImGui_ImplSDL3_Shutdown();
            ImGui::DestroyContext(m_ctx);
            m_ctx = nullptr;
            return false;
        }
        m_window = window;
        m_device = device;
        m_gpu_mode = true;
        return true;
    }

    bool InitHeadless() override
    {
        Shutdown();
        IMGUI_CHECKVERSION();
        m_ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(m_ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(kDefaultDisplayW, kDefaultDisplayH);
        LoadFonts(io);
        m_gpu_mode = false;
        return true;
    }

    void Shutdown() override
    {
        SetTextInputActive(false);
        for (auto& [handle, tex] : m_textures)
        {
            (void)handle;
            if (m_device != nullptr && tex->gpu_tex != nullptr)
            {
                SDL_ReleaseGPUTexture(m_device, tex->gpu_tex);
            }
        }
        m_textures.clear();
        if (m_ctx == nullptr)
        {
            m_window = nullptr;
            m_device = nullptr;
            return;
        }
        ImGui::SetCurrentContext(m_ctx);
        if (m_gpu_mode)
        {
            ImGui_ImplSDLGPU3_Shutdown();
            ImGui_ImplSDL3_Shutdown();
            m_gpu_mode = false;
        }
        ImGui::DestroyContext(m_ctx);
        m_ctx = nullptr;
        m_regular = nullptr;
        m_semibold = nullptr;
        m_window = nullptr;
        m_device = nullptr;
    }

    void ProcessEvent(const SDL_Event& event) override
    {
        if (m_text_input_active)
        {
            CaptureTextInputEvent(event, m_text_input);
        }
        if (m_ctx == nullptr || !m_gpu_mode)
        {
            return;
        }
        ImGui::SetCurrentContext(m_ctx);
        ImGui_ImplSDL3_ProcessEvent(&event);
    }

    void BeginFrame(Vec2 display_size) override
    {
        if (m_ctx == nullptr)
        {
            return;
        }
        ImGui::SetCurrentContext(m_ctx);
        if (m_gpu_mode)
        {
            ImGui_ImplSDLGPU3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
        }
        else
        {
            ImGui::GetIO().DisplaySize = ToIm(display_size);
            UploadHeadlessTextures();
        }
        ImGui::NewFrame();
        m_layer = Layer::Foreground;
    }

    void EndFrame() override
    {
        if (m_ctx == nullptr)
        {
            return;
        }
        ImGui::SetCurrentContext(m_ctx);
        ImGui::Render();
    }

    void PrepareGpu(SDL_GPUCommandBuffer* cmd) override
    {
        if (m_ctx == nullptr || !m_gpu_mode)
        {
            return;
        }
        for (auto& [handle, tex] : m_textures)
        {
            (void)handle;
            if (!tex->uploaded && m_device != nullptr && cmd != nullptr)
            {
                tex->gpu_tex =
                    UploadImGuiGpuTexture(m_device, cmd, tex->width, tex->height, tex->rgba);
                tex->uploaded = tex->gpu_tex != nullptr;
            }
        }
        ImGui::SetCurrentContext(m_ctx);
        if (ImDrawData* dd = ImGui::GetDrawData())
        {
            ImGui_ImplSDLGPU3_PrepareDrawData(dd, cmd);
        }
    }

    void RenderGpu(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass) override
    {
        if (m_ctx == nullptr || !m_gpu_mode)
        {
            return;
        }
        ImGui::SetCurrentContext(m_ctx);
        if (ImDrawData* dd = ImGui::GetDrawData())
        {
            ImGui_ImplSDLGPU3_RenderDrawData(dd, cmd, pass);
        }
    }

    void SetLayer(Layer layer) override { m_layer = layer; }

    [[nodiscard]] InputState Input() const override
    {
        InputState state{};
        if (m_ctx == nullptr)
        {
            return state;
        }
        ImGui::SetCurrentContext(m_ctx);
        const ImGuiIO& io = ImGui::GetIO();
        state.display_size = {io.DisplaySize.x, io.DisplaySize.y};
        state.mouse_pos = {io.MousePos.x, io.MousePos.y};
        state.mouse_wheel = io.MouseWheel;
        state.mouse_left_clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        state.mouse_right_clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        state.arrow_down[static_cast<std::size_t>(ArrowKey::Up)] =
            ImGui::IsKeyDown(ImGuiKey_UpArrow);
        state.arrow_down[static_cast<std::size_t>(ArrowKey::Down)] =
            ImGui::IsKeyDown(ImGuiKey_DownArrow);
        state.arrow_down[static_cast<std::size_t>(ArrowKey::Left)] =
            ImGui::IsKeyDown(ImGuiKey_LeftArrow);
        state.arrow_down[static_cast<std::size_t>(ArrowKey::Right)] =
            ImGui::IsKeyDown(ImGuiKey_RightArrow);
        return state;
    }

    void SetTextInputActive(bool active) override
    {
        if (m_text_input_active == active)
        {
            return;
        }
        m_text_input_active = active;
        if (!active)
        {
            m_text_input = {};
        }
        if (m_window != nullptr)
        {
            if (active)
            {
                SDL_StartTextInput(m_window);
            }
            else
            {
                SDL_StopTextInput(m_window);
            }
        }
    }

    [[nodiscard]] TextInputEvent ConsumeTextInput() override
    {
        return std::exchange(m_text_input, {});
    }

    [[nodiscard]] Vec2 MeasureText(std::string_view text, float size, bool bold) const override
    {
        ImFont* font = bold ? m_semibold : m_regular;
        if (font == nullptr)
        {
            return {};
        }
        const ImVec2 sz =
            font->CalcTextSizeA(size, FLT_MAX, 0.0F, text.data(), text.data() + text.size());
        return {sz.x, sz.y};
    }

    [[nodiscard]] DrawFrameData CaptureDrawData() override
    {
        DrawFrameData out;
        if (m_ctx == nullptr)
        {
            return out;
        }
        ImGui::SetCurrentContext(m_ctx);
        if (!m_gpu_mode)
        {
            UploadHeadlessTextures();
        }
        const ImDrawData* data = ImGui::GetDrawData();
        if (data == nullptr)
        {
            return out;
        }
        std::unordered_map<const ImTextureData*, int> seen;
        for (int n = 0; n < data->CmdLists.Size; ++n)
        {
            AppendDrawList(data->CmdLists[n], seen, out);
        }
        return out;
    }

    void AddRectFilled(const Rect& r, Color32 col, float rounding) override
    {
        ActiveList()->AddRectFilled(ToIm(r.Min()), ToIm(r.Max()), col, rounding);
    }

    void AddRect(const Rect& r, Color32 col, float thickness, float rounding) override
    {
        ActiveList()->AddRect(ToIm(r.Min()), ToIm(r.Max()), col, rounding, thickness);
    }

    void AddRectFilledMultiColor(const Rect& r, Color32 tl, Color32 tr, Color32 br,
                                 Color32 bl) override
    {
        ActiveList()->AddRectFilledMultiColor(ToIm(r.Min()), ToIm(r.Max()), tl, tr, br, bl);
    }

    void AddLine(Vec2 a, Vec2 b, Color32 col, float thickness) override
    {
        ActiveList()->AddLine(ToIm(a), ToIm(b), col, thickness);
    }

    void AddTriangleFilled(Vec2 a, Vec2 b, Vec2 c, Color32 col) override
    {
        ActiveList()->AddTriangleFilled(ToIm(a), ToIm(b), ToIm(c), col);
    }

    void AddCircleFilled(Vec2 center, float radius, Color32 col) override
    {
        ActiveList()->AddCircleFilled(ToIm(center), radius, col);
    }

    void AddConcavePolyFilled(std::span<const Vec2> pts, Color32 col) override
    {
        FillTempPoints(pts);
        ActiveList()->AddConcavePolyFilled(m_tmp_pts.data(), static_cast<int>(m_tmp_pts.size()),
                                           col);
    }

    void AddPolyline(std::span<const Vec2> pts, Color32 col, float thickness, bool closed) override
    {
        FillTempPoints(pts);
        ActiveList()->AddPolyline(m_tmp_pts.data(), static_cast<int>(m_tmp_pts.size()), col,
                                  thickness, closed ? ImDrawFlags_Closed : ImDrawFlags_None);
    }

    void AddText(Vec2 pos, float size, Color32 col, std::string_view text, bool bold) override
    {
        ImFont* font = bold ? m_semibold : m_regular;
        if (font == nullptr)
        {
            return;
        }
        ActiveList()->AddText(font, size, ToIm(pos), col, text.data(), text.data() + text.size());
    }

    [[nodiscard]] TextureHandle CreateTextureRgba8(int width, int height,
                                                   std::span<const std::uint8_t> rgba) override
    {
        constexpr std::size_t kRgbaBytes = 4U;
        const std::size_t expected = static_cast<std::size_t>(std::max(0, width)) *
                                     static_cast<std::size_t>(std::max(0, height)) * kRgbaBytes;
        if (width <= 0 || height <= 0 || rgba.size() < expected)
        {
            return kInvalidTexture;
        }
        const TextureHandle handle = m_next_tex_handle++;
        auto tex = std::make_unique<ManagedImGuiTexture>();
        tex->width = width;
        tex->height = height;
        tex->rgba.assign(rgba.begin(), rgba.begin() + static_cast<std::ptrdiff_t>(expected));
        tex->im_tex.Format = ImTextureFormat_RGBA32;
        tex->im_tex.Width = width;
        tex->im_tex.Height = height;
        tex->im_tex.Pixels = tex->rgba.data();
        m_textures.emplace(handle, std::move(tex));
        return handle;
    }

    void DestroyTexture(TextureHandle handle) override
    {
        const auto it = m_textures.find(handle);
        if (it == m_textures.end())
        {
            return;
        }
        if (m_device != nullptr && it->second->gpu_tex != nullptr)
        {
            SDL_ReleaseGPUTexture(m_device, it->second->gpu_tex);
        }
        m_textures.erase(it);
    }

    void AddImage(SDL_GPUTexture* texture, const Rect& dst, Vec2 uv0, Vec2 uv1,
                  Color32 tint) override
    {
        if (texture == nullptr)
        {
            return;
        }
        ActiveList()->AddImage(
            ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(texture))),
            ToIm(dst.Min()), ToIm(dst.Max()), ToIm(uv0), ToIm(uv1), tint);
    }

    void AddTextureQuad(TextureHandle handle, const Rect& dst, Vec2 uv0, Vec2 uv1,
                        Color32 tint) override
    {
        const auto it = m_textures.find(handle);
        if (it == m_textures.end() || dst.Empty())
        {
            return;
        }
        const ImTextureID id =
            m_gpu_mode
                ? static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(it->second->gpu_tex))
                : static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(&it->second->im_tex));
        if (id == 0U)
        {
            return;
        }
        ActiveList()->AddImage(ImTextureRef(id), ToIm(dst.Min()), ToIm(dst.Max()), ToIm(uv0),
                               ToIm(uv1), tint);
    }

    void PushClipRect(const Rect& r, bool intersect) override
    {
        ActiveList()->PushClipRect(ToIm(r.Min()), ToIm(r.Max()), intersect);
    }

    void PopClipRect() override { ActiveList()->PopClipRect(); }

private:
    void LoadFonts(ImGuiIO& io)
    {
        io.Fonts->Clear();
        m_regular = AddMergedFont(io, FontInterRegularBase85());
        m_semibold = AddMergedFont(io, FontInterSemiBoldBase85());
        io.FontDefault = m_regular;
    }

    [[nodiscard]] ImDrawList* ActiveList() const
    {
        ImGui::SetCurrentContext(m_ctx);
        return m_layer == Layer::Background ? ImGui::GetBackgroundDrawList()
                                            : ImGui::GetForegroundDrawList();
    }

    void FillTempPoints(std::span<const Vec2> pts)
    {
        m_tmp_pts.resize(pts.size());
        for (std::size_t i = 0; i < pts.size(); ++i)
        {
            m_tmp_pts[i] = ToIm(pts[i]);
        }
    }

    ImGuiContext* m_ctx = nullptr;
    ImFont* m_regular = nullptr;
    ImFont* m_semibold = nullptr;
    SDL_Window* m_window = nullptr;
    SDL_GPUDevice* m_device = nullptr;
    bool m_gpu_mode = false;
    bool m_text_input_active = false;
    TextInputEvent m_text_input;
    Layer m_layer = Layer::Foreground;
    std::vector<ImVec2> m_tmp_pts;
    TextureHandle m_next_tex_handle = 1U;
    std::unordered_map<TextureHandle, std::unique_ptr<ManagedImGuiTexture>> m_textures;
};

} // namespace

std::unique_ptr<IBackend> CreateImGuiBackend()
{
    return std::make_unique<CImGuiBackend>();
}

} // namespace engine::ui
