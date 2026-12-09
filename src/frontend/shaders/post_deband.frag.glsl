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

vec3 SampleClamped(vec2 pos, vec2 minTexel, vec2 maxTexel)
{
    return texture(texSrc, clamp(pos, minTexel, maxTexel) / texSize.xy).rgb;
}

void main()
{
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 pos = srcRect.xy + vUv * srcRect.zw;

    vec2 stepPx = max(srcRect.zw / max(vec2(params.z, params.y), vec2(1.0)), vec2(1.0));
    vec3 center = SampleClamped(pos, minTexel, maxTexel);

    const float threshold = 13.0 / 255.0;
    vec3 acc = center * 2.0;
    float wSum = 2.0;

    for (int dy = -1; dy <= 1; ++dy)
    {
        for (int dx = -1; dx <= 1; ++dx)
        {
            if (dx == 0 && dy == 0)
            {
                continue;
            }
            vec3 s = SampleClamped(pos + vec2(float(dx), float(dy)) * stepPx, minTexel, maxTexel);
            vec3 diff = abs(s - center);
            float maxDiff = max(diff.r, max(diff.g, diff.b));
            if (maxDiff <= threshold)
            {
                float spatial = (dx == 0 || dy == 0) ? 1.0 : 0.7;
                float range = 1.0 - (maxDiff / threshold);
                float w = spatial * (0.35 + 0.65 * range);
                acc += s * w;
                wSum += w;
            }
        }
    }

    vec3 wideAcc = acc;
    float wideW = wSum;
    const vec2 wideOffsets[4] = vec2[4](
        vec2(-2.0, 0.0), vec2(2.0, 0.0), vec2(0.0, -2.0), vec2(0.0, 2.0));
    for (int i = 0; i < 4; ++i)
    {
        vec3 s = SampleClamped(pos + wideOffsets[i] * stepPx, minTexel, maxTexel);
        vec3 diff = abs(s - center);
        float maxDiff = max(diff.r, max(diff.g, diff.b));
        if (maxDiff <= threshold)
        {
            float w = 0.5 * (1.0 - maxDiff / threshold);
            wideAcc += s * w;
            wideW += w;
        }
    }

    FragColor = vec4(clamp(wideAcc / max(wideW, 1e-4), 0.0, 1.0), 1.0);
}
