#pragma once

#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_surface.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace engine::ui_test
{

class Raster
{
public:
    Raster(int w, int h) : m_w(w), m_h(h), m_px(static_cast<std::size_t>(w) * h * 4U, 0U)
    {
        for (std::size_t i = 0; i < m_px.size(); i += 4U)
        {
            m_px[i] = 24U;
            m_px[i + 1U] = 40U;
            m_px[i + 2U] = 30U;
            m_px[i + 3U] = 255U;
        }
    }

    void Draw(const ImDrawData* data)
    {
        for (int n = 0; n < data->CmdLists.Size; ++n)
        {
            const ImDrawList* list = data->CmdLists[n];
            for (const ImDrawCmd& cmd : list->CmdBuffer)
            {
                auto* tex = static_cast<ImTextureData*>(reinterpret_cast<void*>(cmd.GetTexID()));
                for (unsigned i = 0; i + 2U < cmd.ElemCount; i += 3U)
                {
                    const ImDrawIdx* idx = list->IdxBuffer.Data + cmd.IdxOffset + i;
                    Triangle(list->VtxBuffer.Data + cmd.VtxOffset, idx, cmd.ClipRect, tex);
                }
            }
        }
    }

    [[nodiscard]] bool Save(const std::string& path) const
    {
        SDL_Surface* surf = SDL_CreateSurfaceFrom(m_w, m_h, SDL_PIXELFORMAT_RGBA32,
                                                  const_cast<std::uint8_t*>(m_px.data()), m_w * 4);
        const bool ok = surf != nullptr && SDL_SavePNG(surf, path.c_str());
        SDL_DestroySurface(surf);
        return ok;
    }

private:
    static float Edge(ImVec2 a, ImVec2 b, float px, float py)
    {
        return ((b.x - a.x) * (py - a.y)) - ((b.y - a.y) * (px - a.x));
    }

    static ImVec4 Unpack(ImU32 c)
    {
        return ImVec4(static_cast<float>(c & 0xFFU), static_cast<float>((c >> 8U) & 0xFFU),
                      static_cast<float>((c >> 16U) & 0xFFU),
                      static_cast<float>((c >> 24U) & 0xFFU));
    }

    void Triangle(const ImDrawVert* verts, const ImDrawIdx* idx, const ImVec4& clip,
                  ImTextureData* tex)
    {
        const ImDrawVert& v0 = verts[idx[0]];
        const ImDrawVert& v1 = verts[idx[1]];
        const ImDrawVert& v2 = verts[idx[2]];
        const float area = Edge(v0.pos, v1.pos, v2.pos.x, v2.pos.y);
        if (std::fabs(area) < 1.0e-6F)
        {
            return;
        }
        const int x0 =
            std::max({0, static_cast<int>(clip.x),
                      static_cast<int>(std::floor(std::min({v0.pos.x, v1.pos.x, v2.pos.x})))});
        const int x1 =
            std::min({m_w - 1, static_cast<int>(clip.z) - 1,
                      static_cast<int>(std::ceil(std::max({v0.pos.x, v1.pos.x, v2.pos.x})))});
        const int y0 =
            std::max({0, static_cast<int>(clip.y),
                      static_cast<int>(std::floor(std::min({v0.pos.y, v1.pos.y, v2.pos.y})))});
        const int y1 =
            std::min({m_h - 1, static_cast<int>(clip.w) - 1,
                      static_cast<int>(std::ceil(std::max({v0.pos.y, v1.pos.y, v2.pos.y})))});
        const ImVec4 c0 = Unpack(v0.col);
        const ImVec4 c1 = Unpack(v1.col);
        const ImVec4 c2 = Unpack(v2.col);
        for (int y = y0; y <= y1; ++y)
        {
            for (int x = x0; x <= x1; ++x)
            {
                const float px = static_cast<float>(x) + 0.5F;
                const float py = static_cast<float>(y) + 0.5F;
                const float w0 = Edge(v1.pos, v2.pos, px, py) / area;
                const float w1 = Edge(v2.pos, v0.pos, px, py) / area;
                const float w2 = 1.0F - w0 - w1;
                if (w0 < -0.001F || w1 < -0.001F || w2 < -0.001F)
                {
                    continue;
                }
                ImVec4 col(c0.x * w0 + c1.x * w1 + c2.x * w2, c0.y * w0 + c1.y * w1 + c2.y * w2,
                           c0.z * w0 + c1.z * w1 + c2.z * w2, c0.w * w0 + c1.w * w1 + c2.w * w2);
                if (tex != nullptr && tex->Pixels != nullptr)
                {
                    const float u = (v0.uv.x * w0 + v1.uv.x * w1 + v2.uv.x * w2) *
                                    static_cast<float>(tex->Width);
                    const float v = (v0.uv.y * w0 + v1.uv.y * w1 + v2.uv.y * w2) *
                                    static_cast<float>(tex->Height);
                    const int tx = std::clamp(static_cast<int>(u), 0, tex->Width - 1);
                    const int ty = std::clamp(static_cast<int>(v), 0, tex->Height - 1);
                    const unsigned char* t =
                        static_cast<const unsigned char*>(tex->GetPixelsAt(tx, ty));
                    const float ta = tex->Format == ImTextureFormat_Alpha8
                                         ? static_cast<float>(t[0])
                                         : static_cast<float>(t[3]);
                    col.w *= ta / 255.0F;
                    if (tex->Format != ImTextureFormat_Alpha8)
                    {
                        col.x *= t[0] / 255.0F;
                        col.y *= t[1] / 255.0F;
                        col.z *= t[2] / 255.0F;
                    }
                }
                Blend(x, y, col);
            }
        }
    }

    void Blend(int x, int y, const ImVec4& col)
    {
        std::uint8_t* d = &m_px[(static_cast<std::size_t>(y) * m_w + x) * 4U];
        const float a = col.w / 255.0F;
        d[0] =
            static_cast<std::uint8_t>(std::clamp((col.x * a) + (d[0] * (1.0F - a)), 0.0F, 255.0F));
        d[1] =
            static_cast<std::uint8_t>(std::clamp((col.y * a) + (d[1] * (1.0F - a)), 0.0F, 255.0F));
        d[2] =
            static_cast<std::uint8_t>(std::clamp((col.z * a) + (d[2] * (1.0F - a)), 0.0F, 255.0F));
    }

    int m_w;
    int m_h;
    std::vector<std::uint8_t> m_px;
};

inline void UploadTextures()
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

}
