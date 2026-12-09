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

vec3 SampleSharpBilinear(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    vec2 scale = max(texSize.zw / max(srcRect.zw, vec2(1.0)), vec2(1.0));
    vec2 p = texelPos - 0.5;
    vec2 fl = floor(p);
    vec2 fr = p - fl;
    vec2 aa = clamp((fr - 0.5) * scale + 0.5, 0.0, 1.0);
    vec2 samplePos = clamp(fl + 0.5 + aa, minTexel, maxTexel);
    return texture(texSrc, samplePos / texSize.xy).rgb;
}

vec3 SampleNearest(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    vec2 samplePos = clamp(floor(texelPos) + 0.5, minTexel, maxTexel);
    return texture(texSrc, samplePos / texSize.xy).rgb;
}

vec3 SampleBilinear(vec2 texelPos, vec2 minTexel, vec2 maxTexel)
{
    vec2 samplePos = clamp(texelPos, minTexel, maxTexel);
    return texture(texSrc, samplePos / texSize.xy).rgb;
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
        float wyj = wy[j];
        float sy = clamp(base.y + float(j - 1) + 0.5, minTexel.y, maxTexel.y);
        vec3 row = vec3(0.0);
        for (int i = 0; i < 4; ++i)
        {
            float sx = clamp(base.x + float(i - 1) + 0.5, minTexel.x, maxTexel.x);
            row += texture(texSrc, vec2(sx, sy) / texSize.xy).rgb * wx[i];
        }
        sum += row * wyj;
    }
    return clamp(sum, 0.0, 1.0);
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
    else
    {
        color = SampleSharpBilinear(texelPos, minTexel, maxTexel);
    }

    FragColor = vec4(color, 1.0);
}
