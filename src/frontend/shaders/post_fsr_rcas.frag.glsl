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

float RcasLuma(vec3 c)
{
    return 0.5 * c.g + 0.25 * (c.r + c.b);
}

vec3 SampleClamped(vec2 pos, vec2 minTexel, vec2 maxTexel)
{
    return texture(texSrc, clamp(pos, minTexel, maxTexel) / texSize.xy).rgb;
}

void main()
{
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 pos = srcRect.xy + vUv * srcRect.zw;

    vec3 e = SampleClamped(pos, minTexel, maxTexel);
    vec3 b = SampleClamped(pos + vec2( 0.0, -1.0), minTexel, maxTexel);
    vec3 d = SampleClamped(pos + vec2(-1.0,  0.0), minTexel, maxTexel);
    vec3 f = SampleClamped(pos + vec2( 1.0,  0.0), minTexel, maxTexel);
    vec3 h = SampleClamped(pos + vec2( 0.0,  1.0), minTexel, maxTexel);

    float lb = RcasLuma(b);
    float ld = RcasLuma(d);
    float le = RcasLuma(e);
    float lf = RcasLuma(f);
    float lh = RcasLuma(h);

    float nz = 0.25 * (lb + ld + lf + lh) - le;
    float lRange = max(max(max(lb, ld), max(le, lf)), lh) - min(min(min(lb, ld), min(le, lf)), lh);
    nz = clamp(abs(nz) / max(lRange, 1e-4), 0.0, 1.0);
    nz = -0.5 * nz + 1.0;

    vec3 mn4 = min(min(b, d), min(f, h));
    vec3 mx4 = max(max(b, d), max(f, h));

    vec3 hitMin = min(mn4, e) / max(4.0 * mx4, vec3(1e-4));
    vec3 hitMax = (1.0 - max(mx4, e)) / min(4.0 * mn4 - 4.0, vec3(-1e-4));
    vec3 lobeRGB = max(-hitMin, hitMax);
    float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0));

    const float sharp = 0.85;
    lobe *= sharp * nz;

    vec3 outCol = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
    FragColor = vec4(clamp(outCol, 0.0, 1.0), 1.0);
}
