#version 450

layout(location = 0) in vec2 vUv;

layout(set = 2, binding = 0) uniform sampler2D texSrc;

layout(set = 3, binding = 0) uniform PostUbo
{
    vec4 srcRect;
    vec4 texSize;
    vec4 params;
};

layout(location = 0) out vec4 FragColor;

vec3 ToLinear(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(2.2));
}

vec3 ToSrgb(vec3 c)
{
    return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2));
}

vec2 WarpUv(vec2 uv)
{
    vec2 centered = uv * 2.0 - 1.0;
    vec2 offset = centered.yx / vec2(6.5, 5.2);
    centered = centered + centered * offset * offset;
    return centered * 0.5 + 0.5;
}

vec3 SampleLinear(vec2 uv, vec2 minTexel, vec2 maxTexel)
{
    vec2 pos = clamp(srcRect.xy + uv * srcRect.zw, minTexel, maxTexel);
    return ToLinear(texture(texSrc, pos / texSize.xy).rgb);
}

vec3 SampleHorizRow(vec2 uv, float rowOffset, float dispW, float dispH, vec2 minTexel, vec2 maxTexel)
{
    float du = 1.0 / dispW;
    float dv = rowOffset / dispH;
    vec2 base = vec2(uv.x, (floor(uv.y * dispH) + 0.5) / dispH + dv);

    vec3 cM2 = SampleLinear(base + vec2(-2.0 * du, 0.0), minTexel, maxTexel);
    vec3 cM1 = SampleLinear(base + vec2(-1.0 * du, 0.0), minTexel, maxTexel);
    vec3 c0  = SampleLinear(base, minTexel, maxTexel);
    vec3 cP1 = SampleLinear(base + vec2( 1.0 * du, 0.0), minTexel, maxTexel);
    vec3 cP2 = SampleLinear(base + vec2( 2.0 * du, 0.0), minTexel, maxTexel);

    float fx = fract(uv.x * dispW) - 0.5;
    const float hardPix = -2.6;
    float wM2 = exp2(hardPix * (fx + 2.0) * (fx + 2.0));
    float wM1 = exp2(hardPix * (fx + 1.0) * (fx + 1.0));
    float w0  = exp2(hardPix * fx * fx);
    float wP1 = exp2(hardPix * (fx - 1.0) * (fx - 1.0));
    float wP2 = exp2(hardPix * (fx - 2.0) * (fx - 2.0));
    float wSum = wM2 + wM1 + w0 + wP1 + wP2;
    return (cM2 * wM2 + cM1 * wM1 + c0 * w0 + cP1 * wP1 + cP2 * wP2) / max(wSum, 1e-4);
}

vec3 SlotMask(vec2 fragCoord)
{
    float x = floor(fragCoord.x);
    float y = floor(fragCoord.y);
    float stagger = mod(floor(x / 3.0), 2.0) * 2.0;
    float slotLine = mod(y + stagger, 4.0) < 1.0 ? 0.86 : 1.0;
    float triad = mod(x, 3.0);
    vec3 rgbMask = vec3(
        triad < 1.0 ? 1.12 : 0.78,
        (triad >= 1.0 && triad < 2.0) ? 1.12 : 0.78,
        triad >= 2.0 ? 1.12 : 0.78);
    return rgbMask * slotLine;
}

void main()
{
    vec2 uv = WarpUv(vUv);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
    {
        FragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    float dispW = max(params.z, 1.0);
    float dispH = max(params.y, 1.0);

    vec3 rowPrev = SampleHorizRow(uv, -1.0, dispW, dispH, minTexel, maxTexel);
    vec3 rowCurr = SampleHorizRow(uv,  0.0, dispW, dispH, minTexel, maxTexel);
    vec3 rowNext = SampleHorizRow(uv,  1.0, dispW, dispH, minTexel, maxTexel);

    float fy = fract(uv.y * dispH) - 0.5;
    float luma = dot(rowCurr, vec3(0.299, 0.587, 0.114));
    float hardScan = mix(-9.5, -5.5, luma);
    float wPrev = exp2(hardScan * (fy + 1.0) * (fy + 1.0));
    float wCurr = exp2(hardScan * fy * fy);
    float wNext = exp2(hardScan * (fy - 1.0) * (fy - 1.0));
    vec3 beam = rowPrev * wPrev + rowCurr * wCurr + rowNext * wNext;

    float convShift = 0.25 / dispW;
    vec3 convR = SampleLinear(uv + vec2( convShift, 0.0), minTexel, maxTexel);
    vec3 convB = SampleLinear(uv + vec2(-convShift, 0.0), minTexel, maxTexel);
    beam.r = mix(beam.r, convR.r * wCurr, 0.12);
    beam.b = mix(beam.b, convB.b * wCurr, 0.12);

    vec3 masked = beam * SlotMask(gl_FragCoord.xy) * 1.18;

    vec2 edge = min(uv, 1.0 - uv) * vec2(26.0, 20.0);
    float bezel = clamp(min(edge.x, edge.y), 0.0, 1.0);
    vec2 centered = uv * 2.0 - 1.0;
    float vignette = clamp(1.0 - dot(centered, centered) * 0.16, 0.68, 1.0);

    FragColor = vec4(ToSrgb(masked * vignette * bezel), 1.0);
}
