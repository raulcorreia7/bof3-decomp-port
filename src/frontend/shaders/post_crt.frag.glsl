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

void main()
{
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 pos = clamp(srcRect.xy + vUv * srcRect.zw, minTexel, maxTexel);
    vec3 color = texture(texSrc, pos / texSize.xy).rgb;

    float dispH = max(params.y, 1.0);
    float scanPhase = fract(vUv.y * dispH) - 0.5;
    float luma = dot(color, vec3(0.299, 0.587, 0.114));
    float beamWidth = mix(0.24, 0.42, luma);
    float scanWeight = exp(-(scanPhase * scanPhase) / (beamWidth * beamWidth));
    float scanFactor = mix(0.66, 1.08, scanWeight);

    float px = floor(gl_FragCoord.x);
    float triad = mod(px, 3.0);
    vec3 grille = vec3(
        triad < 1.0 ? 1.05 : 0.93,
        (triad >= 1.0 && triad < 2.0) ? 1.05 : 0.93,
        triad >= 2.0 ? 1.05 : 0.93);

    vec2 centered = vUv * 2.0 - 1.0;
    float vignette = clamp(1.0 - dot(centered, centered) * 0.14, 0.72, 1.0);
    FragColor = vec4(clamp(color * scanFactor * grille * vignette, 0.0, 1.0), 1.0);
}
