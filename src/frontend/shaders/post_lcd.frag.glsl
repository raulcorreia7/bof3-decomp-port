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

    float dispW = max(params.z, 1.0);
    float dispH = max(params.y, 1.0);
    vec2 cell = fract(vUv * vec2(dispW, dispH));

    float gapX = smoothstep(0.0, 0.12, cell.x) * smoothstep(1.0, 0.88, cell.x);
    float gapY = smoothstep(0.0, 0.14, cell.y) * smoothstep(1.0, 0.86, cell.y);
    float grid = mix(0.76, 1.0, gapX * gapY);

    vec3 sub = vec3(
        smoothstep(0.0, 0.08, cell.x) * smoothstep(0.42, 0.30, cell.x),
        smoothstep(0.28, 0.38, cell.x) * smoothstep(0.74, 0.62, cell.x),
        smoothstep(0.60, 0.70, cell.x) * smoothstep(1.0, 0.90, cell.x));
    vec3 triad = mix(vec3(0.84), vec3(1.16), sub);

    vec3 outCol = pow(clamp(color, 0.0, 1.0), vec3(1.05)) * grid * triad;
    FragColor = vec4(clamp(outCol, 0.0, 1.0), 1.0);
}
