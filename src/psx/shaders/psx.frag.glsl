#version 450

layout(location = 0) in vec4 vertexColor;
layout(location = 1) in vec2 rawUV;
layout(location = 2) flat in uint tpage;
layout(location = 3) flat in uint clut;
layout(location = 4) flat in uint textureMode;
layout(location = 5) flat in uint subPixelMask;
layout(location = 6) flat in uint texelShift;
layout(location = 7) flat in uint indexShift;
layout(location = 8) flat in uint indexMask;
layout(location = 9) flat in uint dither;
layout(location = 10) flat in ivec2 pageBase;
layout(location = 11) flat in uvec4 texWindow;
layout(location = 12) flat in ivec4 uvBounds;

layout(set = 2, binding = 0) uniform sampler2D texVram;
layout(set = 2, binding = 1) uniform sampler2D texDst;

layout(set = 3, binding = 0) uniform FragUbo
{
    uvec4 fragCtrl; // x=setMask, y=checkMask, z=flags(bit0=color24,bits1..2=tex3dFilter), w=ditherScale
};

layout(location = 0) out vec4 FragColor;

const mat4 ditherMatrix = mat4(
    -4.0, +0.0, -3.0, +1.0,
    +2.0, -2.0, +3.0, -1.0,
    -3.0, +1.0, -4.0, +0.0,
    +3.0, -1.0, +2.0, -2.0);

uint rgb5551ToU16(vec4 c)
{
    uint r = uint(c.r * 31.0 + 0.5);
    uint g = uint(c.g * 31.0 + 0.5);
    uint b = uint(c.b * 31.0 + 0.5);
    uint a = c.a >= 0.5 ? 1u : 0u;
    return r | (g << 5u) | (b << 10u) | (a << 15u);
}

ivec2 wrapVram(ivec2 pos)
{
    return pos & ivec2(1023, 511);
}

uvec2 resolveTexelAt(ivec2 coord)
{
    ivec2 snapped = clamp(coord, uvBounds.xy, uvBounds.zw);
    uvec2 wrapped = uvec2(snapped) & 255u;
    return (wrapped & texWindow.xy) | texWindow.zw;
}

vec4 fetchTexelAt(ivec2 coord)
{
    ivec2 texel = ivec2(resolveTexelAt(coord));
    if (textureMode == 1u)
    {
        return texelFetch(texVram, wrapVram(pageBase + texel), 0);
    }
    uint subPixel = uint(texel.x) & subPixelMask;
    ivec2 texelPos = ivec2(texel.x >> texelShift, texel.y);
    uint word16 = rgb5551ToU16(texelFetch(texVram, wrapVram(pageBase + texelPos), 0));
    uint colorIdx = (word16 >> (subPixel * indexShift)) & indexMask;
    ivec2 clutBase = ivec2(int(clut & 63u) * 16, int((clut >> 6u) & 511u));
    return texelFetch(texVram, wrapVram(clutBase + ivec2(int(colorIdx), 0)), 0);
}

void main()
{
    bool color24 = (fragCtrl.z & 1u) != 0u;
    uint tex3dFilter = (fragCtrl.z >> 1u) & 3u;
    bool use3dFilter = (tex3dFilter != 0u) && ((tpage & 0x2000u) != 0u) && (textureMode != 0u);

    vec4 texColor = vec4(1.0, 1.0, 1.0, 0.0);
    if (textureMode != 0u)
    {
        vec2 stableUV = rawUV + vec2(1.0 / 512.0);
        if ((tpage & 0x2000u) != 0u && fragCtrl.w > 1u)
        {
            float maxFix = float(fragCtrl.w - 1u) / float(fragCtrl.w);
            vec2 negStep = max(-dFdx(rawUV), vec2(0.0)) + max(-dFdy(rawUV), vec2(0.0));
            stableUV += min(float(fragCtrl.w - 1u) * negStep, vec2(maxFix));
        }
        ivec2 nearestCoord = ivec2(floor(stableUV));
        texColor = fetchTexelAt(nearestCoord);
        if (use3dFilter)
        {
            vec2 uvPos = stableUV - vec2(0.5);
            ivec2 baseUV = ivec2(floor(uvPos));
            vec2 f = clamp(uvPos - vec2(baseUV), vec2(0.0), vec2(1.0));
            if (tex3dFilter == 2u)
            {
                f = smoothstep(vec2(0.25), vec2(0.75), f);
            }
            vec4 c00 = fetchTexelAt(baseUV);
            vec4 c10 = fetchTexelAt(baseUV + ivec2(1, 0));
            vec4 c01 = fetchTexelAt(baseUV + ivec2(0, 1));
            vec4 c11 = fetchTexelAt(baseUV + ivec2(1, 1));
            float w00 = rgb5551ToU16(c00) != 0u ? (1.0 - f.x) * (1.0 - f.y) : 0.0;
            float w10 = rgb5551ToU16(c10) != 0u ? f.x * (1.0 - f.y) : 0.0;
            float w01 = rgb5551ToU16(c01) != 0u ? (1.0 - f.x) * f.y : 0.0;
            float w11 = rgb5551ToU16(c11) != 0u ? f.x * f.y : 0.0;
            float totalW = w00 + w10 + w01 + w11;
            if (totalW < 0.5)
            {
                discard;
            }
            vec3 blended = (c00.rgb * w00 + c10.rgb * w10 + c01.rgb * w01 + c11.rgb * w11) / totalW;
            texColor = vec4(blended, texColor.a);
        }
        else if (rgb5551ToU16(texColor) == 0u)
        {
            discard;
        }
    }

    ivec3 col8 = ivec3(floor(vertexColor.rgb * 255.0 + 0.5));
    ivec3 rgb8;
    if (textureMode == 0u)
    {
        rgb8 = col8;
    }
    else if (color24)
    {
        ivec3 tex8 = ivec3(floor(texColor.rgb * 255.0 + 0.5));
        rgb8 = min((tex8 * col8) >> 7, ivec3(255));
    }
    else
    {
        ivec3 tex5 = ivec3(floor(texColor.rgb * 31.0 + 0.5));
        rgb8 = min((tex5 * col8) >> 4, ivec3(255));
    }

    if (dither != 0u && !color24)
    {
        int scale = max(int(fragCtrl.w), 1);
        int dx = (int(gl_FragCoord.x) / scale) & 3;
        int dy = (int(gl_FragCoord.y) / scale) & 3;
        rgb8 = clamp(rgb8 + ivec3(int(ditherMatrix[dy][dx])), ivec3(0), ivec3(255));
    }
    ivec3 c5 = rgb8 >> 3;

    bool isSemiTrans = vertexColor.a < 0.75;
    bool texStp = (textureMode != 0u) && (texColor.a >= 0.5);
    bool doBlend = isSemiTrans && ((textureMode == 0u) || texStp);

    if (fragCtrl.y != 0u || doBlend)
    {
        vec4 dst = texelFetch(texDst, ivec2(gl_FragCoord.xy), 0);
        if (fragCtrl.y != 0u && dst.a >= 0.5)
        {
            discard;
        }
        if (doBlend)
        {
            uint abr = (tpage >> 5u) & 3u;
            if (color24)
            {
                ivec3 b8 = ivec3(floor(dst.rgb * 255.0 + 0.5));
                if (abr == 0u)
                {
                    rgb8 = (b8 + rgb8) >> 1;
                }
                else if (abr == 1u)
                {
                    rgb8 = min(ivec3(255), b8 + rgb8);
                }
                else if (abr == 2u)
                {
                    rgb8 = max(ivec3(0), b8 - rgb8);
                }
                else
                {
                    rgb8 = min(ivec3(255), b8 + (rgb8 >> 2));
                }
            }
            else
            {
                ivec3 b5 = ivec3(floor(dst.rgb * 31.0 + 0.5));
                if (abr == 0u)
                {
                    c5 = (b5 + c5) >> 1;
                }
                else if (abr == 1u)
                {
                    c5 = min(ivec3(31), b5 + c5);
                }
                else if (abr == 2u)
                {
                    c5 = max(ivec3(0), b5 - c5);
                }
                else
                {
                    c5 = min(ivec3(31), b5 + (c5 >> 2));
                }
            }
        }
    }

    float outStp = (fragCtrl.x != 0u || texStp) ? 1.0 : 0.0;
    vec3 outRgb = color24 ? (vec3(rgb8) / 255.0) : (vec3(c5) / 31.0);
    FragColor = vec4(outRgb, outStp);
}
