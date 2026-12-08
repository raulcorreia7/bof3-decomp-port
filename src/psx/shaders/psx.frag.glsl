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
    uvec4 fragCtrl; // x=setMask, y=checkMask, z=useDst, w=ditherScale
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

uvec2 resolveTexel()
{
    ivec2 snapped = clamp(ivec2(floor(rawUV + vec2(1.0 / 65536.0))), uvBounds.xy, uvBounds.zw);
    uvec2 wrapped = uvec2(snapped) & 255u;
    return (wrapped & texWindow.xy) | texWindow.zw;
}

ivec2 wrapVram(ivec2 pos)
{
    return pos & ivec2(1023, 511);
}

void main()
{
    vec4 texColor = vec4(1.0, 1.0, 1.0, 0.0);
    if (textureMode == 1u)
    {
        texColor = texelFetch(texVram, wrapVram(pageBase + ivec2(resolveTexel())), 0);
    }
    else if (textureMode == 2u)
    {
        ivec2 texel = ivec2(resolveTexel());
        uint subPixel = uint(texel.x) & subPixelMask;
        ivec2 texelPos = ivec2(texel.x >> texelShift, texel.y);
        uint word16 = rgb5551ToU16(texelFetch(texVram, wrapVram(pageBase + texelPos), 0));
        uint colorIdx = (word16 >> (subPixel * indexShift)) & indexMask;
        ivec2 clutBase = ivec2(int(clut & 63u) * 16, int((clut >> 6u) & 511u));
        texColor = texelFetch(texVram, wrapVram(clutBase + ivec2(int(colorIdx), 0)), 0);
    }

    if (textureMode != 0u && rgb5551ToU16(texColor) == 0u)
    {
        discard;
    }

    ivec3 col8 = ivec3(floor(vertexColor.rgb * 255.0 + 0.5));
    ivec3 rgb8;
    if (textureMode == 0u)
    {
        rgb8 = col8;
    }
    else
    {
        ivec3 tex5 = ivec3(floor(texColor.rgb * 31.0 + 0.5));
        rgb8 = min((tex5 * col8) >> 4, ivec3(255));
    }

    if (dither != 0u)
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
            ivec3 b5 = ivec3(floor(dst.rgb * 31.0 + 0.5));
            uint abr = (tpage >> 5u) & 3u;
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

    float outStp = (fragCtrl.x != 0u || texStp) ? 1.0 : 0.0;
    FragColor = vec4(vec3(c5) / 31.0, outStp);
}
