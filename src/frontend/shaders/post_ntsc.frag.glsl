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

const float kTwoPi = 6.28318530718;

vec3 RgbToYiq(vec3 c)
{
    return vec3(
        dot(c, vec3( 0.299,  0.587,  0.114)),
        dot(c, vec3( 0.5957, -0.2745, -0.3213)),
        dot(c, vec3( 0.2115, -0.5226,  0.3111)));
}

vec3 YiqToRgb(vec3 yiq)
{
    return clamp(vec3(
        yiq.x + 0.9563 * yiq.y + 0.6210 * yiq.z,
        yiq.x - 0.2721 * yiq.y - 0.6474 * yiq.z,
        yiq.x - 1.1070 * yiq.y + 1.7046 * yiq.z), 0.0, 1.0);
}

vec3 SampleClamped(vec2 uv, vec2 minTexel, vec2 maxTexel)
{
    vec2 pos = clamp(srcRect.xy + uv * srcRect.zw, minTexel, maxTexel);
    return texture(texSrc, pos / texSize.xy).rgb;
}

void main()
{
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    float dispW = max(params.z, 1.0);
    float dispH = max(params.y, 1.0);
    float du = 1.0 / dispW;

    float scanline = floor(vUv.y * dispH);
    float colPos = vUv.x * dispW;

    float yAcc = 0.0;
    float iAcc = 0.0;
    float qAcc = 0.0;
    float yW = 0.0;
    float cW = 0.0;

    for (int k = -4; k <= 4; ++k)
    {
        float fk = float(k);
        vec3 rgb = SampleClamped(vUv + vec2(fk * du, 0.0), minTexel, maxTexel);
        vec3 yiq = RgbToYiq(rgb);

        float phase = kTwoPi * ((colPos + fk) / 3.0 + scanline / 3.0);
        float cs = cos(phase);
        float sn = sin(phase);
        float composite = yiq.x + yiq.y * cs + yiq.z * sn;

        float wy = exp(-0.42 * fk * fk);
        float wc = exp(-0.14 * fk * fk);

        float demodY = mix(yiq.x, composite, 0.22);
        float demodI = 2.0 * (composite - yiq.x * 0.85) * cs;
        float demodQ = 2.0 * (composite - yiq.x * 0.85) * sn;

        yAcc += demodY * wy;
        yW += wy;
        iAcc += mix(yiq.y, demodI, 0.35) * wc;
        qAcc += mix(yiq.z, demodQ, 0.35) * wc;
        cW += wc;
    }

    vec3 outYiq = vec3(yAcc / yW, iAcc / cW, qAcc / cW);
    vec3 color = YiqToRgb(outYiq);

    float scanPhase = fract(vUv.y * dispH) - 0.5;
    float scanFactor = mix(0.86, 1.04, exp(-(scanPhase * scanPhase) / 0.14));
    FragColor = vec4(clamp(color * scanFactor, 0.0, 1.0), 1.0);
}
