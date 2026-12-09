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

vec3 ApplyCrtScanline(vec3 color, vec2 uv)
{
    float dispH = max(params.y, 1.0);
    float scanPhase = fract(uv.y * dispH) - 0.5;
    float luma = dot(color, vec3(0.299, 0.587, 0.114));
    float beamWidth = mix(0.24, 0.42, luma);
    float scanWeight = exp(-(scanPhase * scanPhase) / (beamWidth * beamWidth));
    float scanFactor = mix(0.68, 1.08, scanWeight);

    float px = floor(gl_FragCoord.x);
    float triad = mod(px, 3.0);
    vec3 grille = vec3(
        triad < 1.0 ? 1.04 : 0.94,
        (triad >= 1.0 && triad < 2.0) ? 1.04 : 0.94,
        triad >= 2.0 ? 1.04 : 0.94
    );

    vec2 centered = uv * 2.0 - 1.0;
    float vignette = clamp(1.0 - dot(centered, centered) * 0.14, 0.72, 1.0);
    return clamp(color * scanFactor * grille * vignette, 0.0, 1.0);
}

vec3 ApplyLcdGrid(vec3 color, vec2 uv)
{
    vec2 logicalSize = max(vec2(params.z, params.y), vec2(1.0));
    vec2 cell = fract(uv * logicalSize);
    vec2 scale = texSize.zw / logicalSize;
    float gridStrength = smoothstep(1.5, 3.0, min(scale.x, scale.y));
    float edgeX = smoothstep(0.0, 0.08, cell.x) * smoothstep(0.0, 0.08, 1.0 - cell.x);
    float edgeY = smoothstep(0.0, 0.08, cell.y) * smoothstep(0.0, 0.08, 1.0 - cell.y);
    float mask = mix(1.0, 0.78 + 0.22 * (edgeX * edgeY), gridStrength);
    return clamp(color * mask, 0.0, 1.0);
}

void main()
{
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 texelPos = srcRect.xy + vUv * srcRect.zw;
    int preset = int(params.x + 0.5);

    vec3 color;
    if (preset == 1)
    {
        color = SampleNearest(texelPos, minTexel, maxTexel);
    }
    else
    {
        color = SampleSharpBilinear(texelPos, minTexel, maxTexel);
    }

    if (preset == 2)
    {
        color = ApplyCrtScanline(color, vUv);
    }
    else if (preset == 3)
    {
        color = ApplyLcdGrid(color, vUv);
    }

    FragColor = vec4(color, 1.0);
}
