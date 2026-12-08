// clang-format off
#pragma once

namespace psx
{

inline constexpr const char* kPsxVertHlsl = R"hlsl(
cbuffer VertexUbo : register(b0, space1)
{
    float2 drawOffset;
    float2 halfPixel;
    float2 targetSize;
    float2 pad;
};

struct VsIn
{
    int2 pos : TEXCOORD0;
    int2 uv : TEXCOORD1;
    uint2 tc : TEXCOORD2;
    float4 color : TEXCOORD3;
    uint4 twin : TEXCOORD4;
    int4 bounds : TEXCOORD5;
};

struct VsOut
{
    float4 position : SV_Position;
    float4 vertexColor : TEXCOORD0;
    float2 rawUV : TEXCOORD1;
    nointerpolation uint tpage : TEXCOORD2;
    nointerpolation uint clut : TEXCOORD3;
    nointerpolation uint textureMode : TEXCOORD4;
    nointerpolation uint subPixelMask : TEXCOORD5;
    nointerpolation uint texelShift : TEXCOORD6;
    nointerpolation uint indexShift : TEXCOORD7;
    nointerpolation uint indexMask : TEXCOORD8;
    nointerpolation uint dither : TEXCOORD9;
    nointerpolation int2 pageBase : TEXCOORD10;
    nointerpolation uint4 texWindow : TEXCOORD11;
    nointerpolation int4 uvBounds : TEXCOORD12;
};

VsOut main(VsIn input)
{
    VsOut o;
    uint texWord = input.tc.y;
    float x = ((float(input.pos.x) + drawOffset.x) / (targetSize.x * 0.5)) - 1.0;
    float y = ((float(input.pos.y) + drawOffset.y) / (targetSize.y * 0.5)) - 1.0;
    o.position = float4(x, -y, 0.0, 1.0);

    o.vertexColor = input.color;
    o.rawUV = float2(input.uv);
    o.clut = input.tc.x;
    o.tpage = texWord & 0x21FFu;
    o.dither = (texWord & 0x4000u) != 0u ? 1u : 0u;
    o.subPixelMask = 0u;
    o.texelShift = 0u;
    o.indexShift = 0u;
    o.indexMask = 0u;

    if ((texWord & 0x8000u) != 0u)
    {
        o.textureMode = 0u;
    }
    else if ((o.tpage & 0x180u) >= 0x100u)
    {
        o.textureMode = 1u;
    }
    else
    {
        o.textureMode = 2u;
        if ((o.tpage & 0x80u) != 0u)
        {
            o.subPixelMask = 1u;
            o.texelShift = 1u;
            o.indexShift = 8u;
            o.indexMask = 0xFFu;
        }
        else
        {
            o.subPixelMask = 3u;
            o.texelShift = 2u;
            o.indexShift = 4u;
            o.indexMask = 0xFu;
        }
    }

    o.pageBase = int2(int(o.tpage & 0xFu) * 64, int((o.tpage >> 4u) & 1u) * 256);
    o.texWindow = input.twin;
    o.uvBounds = input.bounds;
    return o;
}
)hlsl";

inline constexpr const char* kPsxFragHlsl = R"hlsl(
Texture2D<float4> texVram : register(t0, space2);
SamplerState smpVram : register(s0, space2);
Texture2D<float4> texDst : register(t1, space2);
SamplerState smpDst : register(s1, space2);

cbuffer FragUbo : register(b0, space3)
{
    uint4 fragCtrl;
};

struct PsIn
{
    float4 position : SV_Position;
    float4 vertexColor : TEXCOORD0;
    float2 rawUV : TEXCOORD1;
    nointerpolation uint tpage : TEXCOORD2;
    nointerpolation uint clut : TEXCOORD3;
    nointerpolation uint textureMode : TEXCOORD4;
    nointerpolation uint subPixelMask : TEXCOORD5;
    nointerpolation uint texelShift : TEXCOORD6;
    nointerpolation uint indexShift : TEXCOORD7;
    nointerpolation uint indexMask : TEXCOORD8;
    nointerpolation uint dither : TEXCOORD9;
    nointerpolation int2 pageBase : TEXCOORD10;
    nointerpolation uint4 texWindow : TEXCOORD11;
    nointerpolation int4 uvBounds : TEXCOORD12;
};

static const int kDither[16] = {
    -4, 0, -3, 1,
    2, -2, 3, -1,
    -3, 1, -4, 0,
    3, -1, 2, -2
};

uint rgb5551ToU16(float4 c)
{
    uint r = uint(c.r * 31.0 + 0.5);
    uint g = uint(c.g * 31.0 + 0.5);
    uint b = uint(c.b * 31.0 + 0.5);
    uint a = c.a >= 0.5 ? 1u : 0u;
    return r | (g << 5u) | (b << 10u) | (a << 15u);
}

int2 wrapVram(int2 pos)
{
    return pos & int2(1023, 511);
}

uint2 resolveTexelAt(PsIn input, int2 coord)
{
    int2 snapped = clamp(coord, input.uvBounds.xy, input.uvBounds.zw);
    uint2 wrapped = uint2(snapped) & 255u;
    return (wrapped & input.texWindow.xy) | input.texWindow.zw;
}

float4 fetchTexelAt(PsIn input, int2 coord)
{
    int2 texel = int2(resolveTexelAt(input, coord));
    if (input.textureMode == 1u)
    {
        return texVram.Load(int3(wrapVram(input.pageBase + texel), 0));
    }
    uint subPixel = uint(texel.x) & input.subPixelMask;
    int2 texelPos = int2(texel.x >> input.texelShift, texel.y);
    uint word16 = rgb5551ToU16(texVram.Load(int3(wrapVram(input.pageBase + texelPos), 0)));
    uint colorIdx = (word16 >> (subPixel * input.indexShift)) & input.indexMask;
    int2 clutBase = int2(int(input.clut & 63u) * 16, int((input.clut >> 6u) & 511u));
    return texVram.Load(int3(wrapVram(clutBase + int2(int(colorIdx), 0)), 0));
}

float4 main(PsIn input) : SV_Target0
{
    bool color24 = (fragCtrl.z & 1u) != 0u;
    uint tex3dFilter = (fragCtrl.z >> 1u) & 3u;
    bool use3dFilter = (tex3dFilter != 0u) && ((input.tpage & 0x2000u) != 0u) && (input.textureMode != 0u);

    float4 texColor = float4(1.0, 1.0, 1.0, 0.0);
    if (input.textureMode != 0u)
    {
        int2 nearestCoord = int2(floor(input.rawUV + float2(1.0 / 65536.0, 1.0 / 65536.0)));
        texColor = fetchTexelAt(input, nearestCoord);
        if (use3dFilter)
        {
            float2 uvPos = input.rawUV - float2(0.5, 0.5);
            int2 baseUV = int2(floor(uvPos));
            float2 f = clamp(uvPos - float2(baseUV), float2(0.0, 0.0), float2(1.0, 1.0));
            if (tex3dFilter == 2u)
            {
                f = smoothstep(float2(0.25, 0.25), float2(0.75, 0.75), f);
            }
            float4 c00 = fetchTexelAt(input, baseUV);
            float4 c10 = fetchTexelAt(input, baseUV + int2(1, 0));
            float4 c01 = fetchTexelAt(input, baseUV + int2(0, 1));
            float4 c11 = fetchTexelAt(input, baseUV + int2(1, 1));
            float w00 = rgb5551ToU16(c00) != 0u ? (1.0 - f.x) * (1.0 - f.y) : 0.0;
            float w10 = rgb5551ToU16(c10) != 0u ? f.x * (1.0 - f.y) : 0.0;
            float w01 = rgb5551ToU16(c01) != 0u ? (1.0 - f.x) * f.y : 0.0;
            float w11 = rgb5551ToU16(c11) != 0u ? f.x * f.y : 0.0;
            float totalW = w00 + w10 + w01 + w11;
            if (totalW < 0.5)
            {
                discard;
            }
            float3 blended = (c00.rgb * w00 + c10.rgb * w10 + c01.rgb * w01 + c11.rgb * w11) / totalW;
            texColor = float4(blended, texColor.a);
        }
        else if (rgb5551ToU16(texColor) == 0u)
        {
            discard;
        }
    }

    int3 col8 = int3(floor(input.vertexColor.rgb * 255.0 + 0.5));
    int3 rgb8;
    if (input.textureMode == 0u)
    {
        rgb8 = col8;
    }
    else if (color24)
    {
        int3 tex8 = int3(floor(texColor.rgb * 255.0 + 0.5));
        rgb8 = min((tex8 * col8) >> 7, int3(255, 255, 255));
    }
    else
    {
        int3 tex5 = int3(floor(texColor.rgb * 31.0 + 0.5));
        rgb8 = min((tex5 * col8) >> 4, int3(255, 255, 255));
    }

    if (input.dither != 0u && !color24)
    {
        int scale = max(int(fragCtrl.w), 1);
        int dx = (int(input.position.x) / scale) & 3;
        int dy = (int(input.position.y) / scale) & 3;
        int off = kDither[(dy << 2) | dx];
        rgb8 = clamp(rgb8 + int3(off, off, off), int3(0, 0, 0), int3(255, 255, 255));
    }
    int3 c5 = rgb8 >> 3;

    bool isSemiTrans = input.vertexColor.a < 0.75;
    bool texStp = (input.textureMode != 0u) && (texColor.a >= 0.5);
    bool doBlend = isSemiTrans && ((input.textureMode == 0u) || texStp);

    if (fragCtrl.y != 0u || doBlend)
    {
        float4 dst = texDst.Load(int3(int2(input.position.xy), 0));
        if (fragCtrl.y != 0u && dst.a >= 0.5)
        {
            discard;
        }
        if (doBlend)
        {
            uint abr = (input.tpage >> 5u) & 3u;
            if (color24)
            {
                int3 b8 = int3(floor(dst.rgb * 255.0 + 0.5));
                if (abr == 0u)
                {
                    rgb8 = (b8 + rgb8) >> 1;
                }
                else if (abr == 1u)
                {
                    rgb8 = min(int3(255, 255, 255), b8 + rgb8);
                }
                else if (abr == 2u)
                {
                    rgb8 = max(int3(0, 0, 0), b8 - rgb8);
                }
                else
                {
                    rgb8 = min(int3(255, 255, 255), b8 + (rgb8 >> 2));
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
                    c5 = min(int3(31, 31, 31), b5 + c5);
                }
                else if (abr == 2u)
                {
                    c5 = max(int3(0, 0, 0), b5 - c5);
                }
                else
                {
                    c5 = min(int3(31, 31, 31), b5 + (c5 >> 2));
                }
            }
        }
    }

    float outStp = (fragCtrl.x != 0u || texStp) ? 1.0 : 0.0;
    float3 outRgb = color24 ? (float3(rgb8) / 255.0) : (float3(c5) / 31.0);
    return float4(outRgb, outStp);
}
)hlsl";

inline constexpr const char* kClearVertHlsl = R"hlsl(
cbuffer ClearUbo : register(b0, space1)
{
    float2 targetSize;
    float2 pad;
};

struct VsIn
{
    int2 pos : TEXCOORD0;
    float4 color : TEXCOORD1;
};

struct VsOut
{
    float4 position : SV_Position;
    float4 color : TEXCOORD0;
};

VsOut main(VsIn input)
{
    VsOut o;
    float x = (float(input.pos.x) / (targetSize.x * 0.5)) - 1.0;
    float y = (float(input.pos.y) / (targetSize.y * 0.5)) - 1.0;
    o.position = float4(x, -y, 0.0, 1.0);
    o.color = float4(input.color.rgb, 0.0);
    return o;
}
)hlsl";

inline constexpr const char* kClearFragHlsl = R"hlsl(
struct PsIn
{
    float4 position : SV_Position;
    float4 color : TEXCOORD0;
};

float4 main(PsIn input) : SV_Target0
{
    return input.color;
}
)hlsl";

}
