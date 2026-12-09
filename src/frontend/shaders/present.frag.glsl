#version 450

layout(location = 0) in vec2 vUv;

layout(set = 2, binding = 0) uniform sampler2D texSrc;

layout(set = 3, binding = 0) uniform PresentUbo
{
    vec4 srcRect;
    vec4 texSize;
    vec4 params;
};

layout(location = 0) out vec4 FragColor;

const float kPi = 3.14159265358979323846;

vec3 SampleClamped(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    return texture(texSrc, clamp(texelPos, minTexel, maxTexel) / texSize.xy).rgb;
}

vec3 SampleSharpBilinear(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    vec2 scale = max(texSize.zw / max(srcRect.zw, vec2(1.0)), vec2(1.0));
    vec2 p = texelPos - 0.5;
    vec2 fl = floor(p);
    vec2 fr = p - fl;
    vec2 aa = clamp((fr - 0.5) * scale + 0.5, 0.0, 1.0);
    return SampleClamped(fl + 0.5 + aa, minTexel, maxTexel);
}

vec3 SampleNearest(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    return SampleClamped(floor(texelPos) + 0.5, minTexel, maxTexel);
}

vec3 SampleBilinear(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    return SampleClamped(texelPos, minTexel, maxTexel);
}

vec3 SamplePixelArtAA(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    vec2 dudv = max(fwidth(texelPos), vec2(1.0 / 64.0));
    vec2 seam = floor(texelPos + 0.5);
    vec2 adj = seam + clamp((texelPos - seam) / dudv, vec2(-0.5), vec2(0.5));
    return SampleClamped(adj, minTexel, maxTexel);
}

vec4 CatmullRomWeights(float t)
{
    float t2 = t * t;
    float t3 = t2 * t;
    return vec4(
        -0.5 * t3 + t2 - 0.5 * t,
        1.5 * t3 - 2.5 * t2 + 1.0,
        -1.5 * t3 + 2.0 * t2 + 0.5 * t,
        0.5 * t3 - 0.5 * t2);
}

vec3 SampleBicubic(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    vec2 p = texelPos - 0.5;
    vec2 base = floor(p);
    vec2 frac = p - base;
    vec4 wx = CatmullRomWeights(frac.x);
    vec4 wy = CatmullRomWeights(frac.y);
    vec3 sum = vec3(0.0);
    for (int j = 0; j < 4; ++j)
    {
        float sy = clamp(base.y + float(j - 1) + 0.5, minTexel.y, maxTexel.y);
        vec3 row = vec3(0.0);
        for (int i = 0; i < 4; ++i)
        {
            float sx = clamp(base.x + float(i - 1) + 0.5, minTexel.x, maxTexel.x);
            row += texture(texSrc, vec2(sx, sy) / texSize.xy).rgb * wx[i];
        }
        sum += row * wy[j];
    }
    return clamp(sum, 0.0, 1.0);
}

float Lanczos2Weight(float x)
{
    float ax = abs(x);
    if (ax < 1e-4)
    {
        return 1.0;
    }
    if (ax >= 2.0)
    {
        return 0.0;
    }
    float px = kPi * ax;
    return (sin(px) / px) * (sin(px * 0.5) / (px * 0.5));
}

vec3 SampleLanczos2(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    vec2 p = texelPos - 0.5;
    vec2 base = floor(p);
    vec2 frac = p - base;
    vec4 wx = vec4(
        Lanczos2Weight(frac.x + 1.0),
        Lanczos2Weight(frac.x),
        Lanczos2Weight(1.0 - frac.x),
        Lanczos2Weight(2.0 - frac.x));
    vec4 wy = vec4(
        Lanczos2Weight(frac.y + 1.0),
        Lanczos2Weight(frac.y),
        Lanczos2Weight(1.0 - frac.y),
        Lanczos2Weight(2.0 - frac.y));
    wx /= max(wx.x + wx.y + wx.z + wx.w, 1e-5);
    wy /= max(wy.x + wy.y + wy.z + wy.w, 1e-5);

    vec3 sum = vec3(0.0);
    vec3 lo = vec3(1.0);
    vec3 hi = vec3(0.0);
    for (int j = 0; j < 4; ++j)
    {
        float sy = clamp(base.y + float(j - 1) + 0.5, minTexel.y, maxTexel.y);
        vec3 row = vec3(0.0);
        for (int i = 0; i < 4; ++i)
        {
            float sx = clamp(base.x + float(i - 1) + 0.5, minTexel.x, maxTexel.x);
            vec3 c = texture(texSrc, vec2(sx, sy) / texSize.xy).rgb;
            if ((i == 1 || i == 2) && (j == 1 || j == 2))
            {
                lo = min(lo, c);
                hi = max(hi, c);
            }
            row += c * wx[i];
        }
        sum += row * wy[j];
    }
    return clamp(sum, lo, hi);
}

vec3 SampleCas(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    vec2 stepPx = max(srcRect.zw / max(texSize.zw, vec2(1.0)), vec2(0.5));
    vec3 e = SampleBilinear(texelPos, minTexel, maxTexel);
    vec3 b = SampleBilinear(texelPos + vec2(0.0, -stepPx.y), minTexel, maxTexel);
    vec3 d = SampleBilinear(texelPos + vec2(-stepPx.x, 0.0), minTexel, maxTexel);
    vec3 f = SampleBilinear(texelPos + vec2(stepPx.x, 0.0), minTexel, maxTexel);
    vec3 h = SampleBilinear(texelPos + vec2(0.0, stepPx.y), minTexel, maxTexel);

    vec3 mn = min(min(min(d, e), min(f, b)), h);
    vec3 mx = max(max(max(d, e), max(f, b)), h);
    vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));
    const float peak = -1.0 / 5.5;
    vec3 w = amp * peak;
    vec3 num = (b + d + f + h) * w + e;
    vec3 den = 1.0 + 4.0 * w;
    return clamp(num / max(den, vec3(1e-4)), 0.0, 1.0);
}

void main()
{
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 texelPos = srcRect.xy + vUv * srcRect.zw;
    int filterMode = int(params.x + 0.5);

    vec3 color;
    if (filterMode == 1)
    {
        color = SampleNearest(texelPos, minTexel, maxTexel);
    }
    else if (filterMode == 2)
    {
        color = SampleBilinear(texelPos, minTexel, maxTexel);
    }
    else if (filterMode == 3)
    {
        color = SampleBicubic(texelPos, minTexel, maxTexel);
    }
    else if (filterMode == 4)
    {
        color = SamplePixelArtAA(texelPos, minTexel, maxTexel);
    }
    else if (filterMode == 5)
    {
        color = SampleLanczos2(texelPos, minTexel, maxTexel);
    }
    else if (filterMode == 6)
    {
        color = SampleCas(texelPos, minTexel, maxTexel);
    }
    else
    {
        color = SampleSharpBilinear(texelPos, minTexel, maxTexel);
    }

    FragColor = vec4(color, 1.0);
}
