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

float Luma(vec3 c)
{
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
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

    const float threshold = 0.08;
    const float localContrastFactor = 2.0;

    float lC = Luma(SampleClamped(pos, minTexel, maxTexel));
    float lL = Luma(SampleClamped(pos + vec2(-1.0,  0.0), minTexel, maxTexel));
    float lT = Luma(SampleClamped(pos + vec2( 0.0, -1.0), minTexel, maxTexel));
    float lR = Luma(SampleClamped(pos + vec2( 1.0,  0.0), minTexel, maxTexel));
    float lB = Luma(SampleClamped(pos + vec2( 0.0,  1.0), minTexel, maxTexel));
    float lLL = Luma(SampleClamped(pos + vec2(-2.0,  0.0), minTexel, maxTexel));
    float lTT = Luma(SampleClamped(pos + vec2( 0.0, -2.0), minTexel, maxTexel));

    float dL = abs(lC - lL);
    float dT = abs(lC - lT);
    vec2 edges = step(vec2(threshold), vec2(dL, dT));
    if (dot(edges, vec2(1.0)) == 0.0)
    {
        FragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    float dR = abs(lC - lR);
    float dB = abs(lC - lB);
    float maxDelta = max(max(dL, dT), max(dR, dB));
    float dLL = abs(lL - lLL);
    float dTT = abs(lT - lTT);
    maxDelta = max(maxDelta, max(dLL, dTT));

    edges *= step(vec2(maxDelta), localContrastFactor * vec2(dL, dT));
    FragColor = vec4(edges, 0.0, 1.0);
}
