#version 450

layout(location = 0) in ivec2 pos;
layout(location = 1) in ivec2 uv;
layout(location = 2) in uvec2 tc;
layout(location = 3) in vec4 color;
layout(location = 4) in uvec4 twin;
layout(location = 5) in ivec4 bounds;

layout(set = 1, binding = 0) uniform VertexUbo
{
    vec2 drawOffset;
    vec2 halfPixel;
    vec2 targetSize;
    vec2 polyShift;
};

layout(location = 0) out vec4 vertexColor;
layout(location = 1) out vec2 rawUV;
layout(location = 2) flat out uint tpage;
layout(location = 3) flat out uint clut;
layout(location = 4) flat out uint textureMode;
layout(location = 5) flat out uint subPixelMask;
layout(location = 6) flat out uint texelShift;
layout(location = 7) flat out uint indexShift;
layout(location = 8) flat out uint indexMask;
layout(location = 9) flat out uint dither;
layout(location = 10) flat out ivec2 pageBase;
layout(location = 11) flat out uvec4 texWindow;
layout(location = 12) flat out ivec4 uvBounds;

void main()
{
    uint texWord = tc.y;
    bool isPoly = (texWord & 0x2000u) != 0u;
    vec2 shift = isPoly ? polyShift : vec2(0.0);
    float x = ((float(pos.x) + drawOffset.x + shift.x) / (targetSize.x * 0.5)) - 1.0;
    float y = ((float(pos.y) + drawOffset.y + shift.y) / (targetSize.y * 0.5)) - 1.0;
    gl_Position = vec4(x, -y, 0.0, 1.0);

    vertexColor = color;
    rawUV = isPoly ? vec2(uv) : (vec2(uv) - halfPixel);
    clut = tc.x;
    tpage = texWord & 0x21FFu;
    dither = ((texWord & 0x4000u) != 0u ? 1u : 0u) | ((texWord & 0x1000u) != 0u ? 2u : 0u);
    subPixelMask = 0u;
    texelShift = 0u;
    indexShift = 0u;
    indexMask = 0u;

    if ((texWord & 0x8000u) != 0u)
    {
        textureMode = 0u;
    }
    else if ((tpage & 0x180u) >= 0x100u)
    {
        textureMode = 1u;
    }
    else
    {
        textureMode = 2u;
        if ((tpage & 0x80u) != 0u)
        {
            subPixelMask = 1u;
            texelShift = 1u;
            indexShift = 8u;
            indexMask = 0xFFu;
        }
        else
        {
            subPixelMask = 3u;
            texelShift = 2u;
            indexShift = 4u;
            indexMask = 0xFu;
        }
    }

    pageBase = ivec2(int(tpage & 0xFu) * 64, int((tpage >> 4u) & 1u) * 256);
    texWindow = twin;
    uvBounds = bounds;
}
