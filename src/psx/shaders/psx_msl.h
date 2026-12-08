// clang-format off
#pragma once

namespace psx
{

inline constexpr const char* kPsxVertMsl = R"msl(
#include <metal_stdlib>
using namespace metal;

struct VertexUbo
{
    float2 drawOffset;
    float2 halfPixel;
    float2 targetSize;
    float2 pad;
};

struct VsIn
{
    int2 pos [[attribute(0)]];
    int2 uv [[attribute(1)]];
    uint2 tc [[attribute(2)]];
    float4 color [[attribute(3)]];
    uint4 twin [[attribute(4)]];
    int4 bounds [[attribute(5)]];
};

struct VsOut
{
    float4 position [[position]];
    float4 vertexColor;
    float2 rawUV;
    uint tpage [[flat]];
    uint clut [[flat]];
    uint textureMode [[flat]];
    uint subPixelMask [[flat]];
    uint texelShift [[flat]];
    uint indexShift [[flat]];
    uint indexMask [[flat]];
    uint dither [[flat]];
    int2 pageBase [[flat]];
    uint4 texWindow [[flat]];
    int4 uvBounds [[flat]];
};

vertex VsOut main0(VsIn in [[stage_in]], constant VertexUbo& ubo [[buffer(0)]])
{
    VsOut out;
    uint texWord = in.tc.y;
    float x = ((float(in.pos.x) + ubo.drawOffset.x) / (ubo.targetSize.x * 0.5)) - 1.0;
    float y = ((float(in.pos.y) + ubo.drawOffset.y) / (ubo.targetSize.y * 0.5)) - 1.0;
    out.position = float4(x, -y, 0.0, 1.0);

    out.vertexColor = in.color;
    out.rawUV = float2(in.uv);
    out.clut = in.tc.x;
    out.tpage = texWord & 0x21FFu;
    out.dither = (texWord & 0x4000u) != 0u ? 1u : 0u;
    out.subPixelMask = 0u;
    out.texelShift = 0u;
    out.indexShift = 0u;
    out.indexMask = 0u;

    if ((texWord & 0x8000u) != 0u)
    {
        out.textureMode = 0u;
    }
    else if ((out.tpage & 0x180u) >= 0x100u)
    {
        out.textureMode = 1u;
    }
    else
    {
        out.textureMode = 2u;
        if ((out.tpage & 0x80u) != 0u)
        {
            out.subPixelMask = 1u;
            out.texelShift = 1u;
            out.indexShift = 8u;
            out.indexMask = 0xFFu;
        }
        else
        {
            out.subPixelMask = 3u;
            out.texelShift = 2u;
            out.indexShift = 4u;
            out.indexMask = 0xFu;
        }
    }

    out.pageBase = int2(int(out.tpage & 0xFu) * 64, int((out.tpage >> 4u) & 1u) * 256);
    out.texWindow = in.twin;
    out.uvBounds = in.bounds;
    return out;
}
)msl";

inline constexpr const char* kPsxFragMsl = R"msl(
#include <metal_stdlib>
using namespace metal;

struct FragUbo
{
    uint4 fragCtrl;
};

struct PsIn
{
    float4 position [[position]];
    float4 vertexColor;
    float2 rawUV;
    uint tpage [[flat]];
    uint clut [[flat]];
    uint textureMode [[flat]];
    uint subPixelMask [[flat]];
    uint texelShift [[flat]];
    uint indexShift [[flat]];
    uint indexMask [[flat]];
    uint dither [[flat]];
    int2 pageBase [[flat]];
    uint4 texWindow [[flat]];
    int4 uvBounds [[flat]];
};

constant int kDither[16] = {
    -4, 0, -3, 1,
    2, -2, 3, -1,
    -3, 1, -4, 0,
    3, -1, 2, -2
};

inline uint rgb5551ToU16(float4 c)
{
    uint r = uint(c.r * 31.0 + 0.5);
    uint g = uint(c.g * 31.0 + 0.5);
    uint b = uint(c.b * 31.0 + 0.5);
    uint a = c.a >= 0.5 ? 1u : 0u;
    return r | (g << 5u) | (b << 10u) | (a << 15u);
}

inline uint2 wrapVram(int2 pos)
{
    return uint2(pos & int2(1023, 511));
}

inline uint2 resolveTexelAt(PsIn in, int2 coord)
{
    int2 snapped = clamp(coord, in.uvBounds.xy, in.uvBounds.zw);
    uint2 wrapped = uint2(snapped) & 255u;
    return (wrapped & in.texWindow.xy) | in.texWindow.zw;
}

inline float4 fetchTexelAt(PsIn in, texture2d<float> texVram, int2 coord)
{
    int2 texel = int2(resolveTexelAt(in, coord));
    if (in.textureMode == 1u)
    {
        return texVram.read(wrapVram(in.pageBase + texel));
    }
    uint subPixel = uint(texel.x) & in.subPixelMask;
    int2 texelPos = int2(texel.x >> in.texelShift, texel.y);
    uint word16 = rgb5551ToU16(texVram.read(wrapVram(in.pageBase + texelPos)));
    uint colorIdx = (word16 >> (subPixel * in.indexShift)) & in.indexMask;
    int2 clutBase = int2(int(in.clut & 63u) * 16, int((in.clut >> 6u) & 511u));
    return texVram.read(wrapVram(clutBase + int2(int(colorIdx), 0)));
}

fragment float4 main0(PsIn in [[stage_in]],
                      texture2d<float> texVram [[texture(0)]],
                      sampler smpVram [[sampler(0)]],
                      texture2d<float> texDst [[texture(1)]],
                      sampler smpDst [[sampler(1)]],
                      constant FragUbo& fubo [[buffer(0)]])
{
    (void)smpVram;
    (void)smpDst;
    bool color24 = (fubo.fragCtrl.z & 1u) != 0u;
    uint tex3dFilter = (fubo.fragCtrl.z >> 1u) & 3u;
    bool use3dFilter = (tex3dFilter != 0u) && ((in.tpage & 0x2000u) != 0u) && (in.textureMode != 0u);

    float4 texColor = float4(1.0, 1.0, 1.0, 0.0);
    if (in.textureMode != 0u)
    {
        int2 nearestCoord = int2(floor(in.rawUV + float2(1.0 / 65536.0)));
        texColor = fetchTexelAt(in, texVram, nearestCoord);
        if (use3dFilter)
        {
            float2 uvPos = in.rawUV - float2(0.5);
            int2 baseUV = int2(floor(uvPos));
            float2 f = clamp(uvPos - float2(baseUV), float2(0.0), float2(1.0));
            if (tex3dFilter == 2u)
            {
                f = smoothstep(float2(0.25), float2(0.75), f);
            }
            float4 c00 = fetchTexelAt(in, texVram, baseUV);
            float4 c10 = fetchTexelAt(in, texVram, baseUV + int2(1, 0));
            float4 c01 = fetchTexelAt(in, texVram, baseUV + int2(0, 1));
            float4 c11 = fetchTexelAt(in, texVram, baseUV + int2(1, 1));
            float w00 = rgb5551ToU16(c00) != 0u ? (1.0 - f.x) * (1.0 - f.y) : 0.0;
            float w10 = rgb5551ToU16(c10) != 0u ? f.x * (1.0 - f.y) : 0.0;
            float w01 = rgb5551ToU16(c01) != 0u ? (1.0 - f.x) * f.y : 0.0;
            float w11 = rgb5551ToU16(c11) != 0u ? f.x * f.y : 0.0;
            float totalW = w00 + w10 + w01 + w11;
            if (totalW < 0.5)
            {
                discard_fragment();
            }
            float3 blended = (c00.rgb * w00 + c10.rgb * w10 + c01.rgb * w01 + c11.rgb * w11) / totalW;
            texColor = float4(blended, texColor.a);
        }
        else if (rgb5551ToU16(texColor) == 0u)
        {
            discard_fragment();
        }
    }

    int3 col8 = int3(floor(in.vertexColor.rgb * 255.0 + 0.5));
    int3 rgb8;
    if (in.textureMode == 0u)
    {
        rgb8 = col8;
    }
    else if (color24)
    {
        int3 tex8 = int3(floor(texColor.rgb * 255.0 + 0.5));
        rgb8 = min((tex8 * col8) >> 7, int3(255));
    }
    else
    {
        int3 tex5 = int3(floor(texColor.rgb * 31.0 + 0.5));
        rgb8 = min((tex5 * col8) >> 4, int3(255));
    }

    if (in.dither != 0u && !color24)
    {
        int scale = max(int(fubo.fragCtrl.w), 1);
        int dx = (int(in.position.x) / scale) & 3;
        int dy = (int(in.position.y) / scale) & 3;
        rgb8 = clamp(rgb8 + int3(kDither[(dy << 2) | dx]), int3(0), int3(255));
    }
    int3 c5 = rgb8 >> 3;

    bool isSemiTrans = in.vertexColor.a < 0.75;
    bool texStp = (in.textureMode != 0u) && (texColor.a >= 0.5);
    bool doBlend = isSemiTrans && ((in.textureMode == 0u) || texStp);

    if (fubo.fragCtrl.y != 0u || doBlend)
    {
        float4 dst = texDst.read(uint2(in.position.xy));
        if (fubo.fragCtrl.y != 0u && dst.a >= 0.5)
        {
            discard_fragment();
        }
        if (doBlend)
        {
            uint abr = (in.tpage >> 5u) & 3u;
            if (color24)
            {
                int3 b8 = int3(floor(dst.rgb * 255.0 + 0.5));
                if (abr == 0u)
                {
                    rgb8 = (b8 + rgb8) >> 1;
                }
                else if (abr == 1u)
                {
                    rgb8 = min(int3(255), b8 + rgb8);
                }
                else if (abr == 2u)
                {
                    rgb8 = max(int3(0), b8 - rgb8);
                }
                else
                {
                    rgb8 = min(int3(255), b8 + (rgb8 >> 2));
                }
            }
            else
            {
                int3 b5 = int3(floor(dst.rgb * 31.0 + 0.5));
                if (abr == 0u)
                {
                    c5 = (b5 + c5) >> 1;
                }
                else if (abr == 1u)
                {
                    c5 = min(int3(31), b5 + c5);
                }
                else if (abr == 2u)
                {
                    c5 = max(int3(0), b5 - c5);
                }
                else
                {
                    c5 = min(int3(31), b5 + (c5 >> 2));
                }
            }
        }
    }

    float outStp = (fubo.fragCtrl.x != 0u || texStp) ? 1.0 : 0.0;
    float3 outRgb = color24 ? (float3(rgb8) / 255.0) : (float3(c5) / 31.0);
    return float4(outRgb, outStp);
}
)msl";

inline constexpr const char* kClearVertMsl = R"msl(
#include <metal_stdlib>
using namespace metal;

struct ClearUbo
{
    float2 targetSize;
    float2 pad;
};

struct VsIn
{
    int2 pos [[attribute(0)]];
    float4 color [[attribute(1)]];
};

struct VsOut
{
    float4 position [[position]];
    float4 color;
};

vertex VsOut main0(VsIn in [[stage_in]], constant ClearUbo& ubo [[buffer(0)]])
{
    VsOut out;
    float x = (float(in.pos.x) / (ubo.targetSize.x * 0.5)) - 1.0;
    float y = (float(in.pos.y) / (ubo.targetSize.y * 0.5)) - 1.0;
    out.position = float4(x, -y, 0.0, 1.0);
    out.color = float4(in.color.rgb, 0.0);
    return out;
}
)msl";

inline constexpr const char* kClearFragMsl = R"msl(
#include <metal_stdlib>
using namespace metal;

struct PsIn
{
    float4 position [[position]];
    float4 color;
};

fragment float4 main0(PsIn in [[stage_in]])
{
    return in.color;
}
)msl";

}
