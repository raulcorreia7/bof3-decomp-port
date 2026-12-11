#version 450

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vCol;

layout(set = 2, binding = 0) uniform sampler2D texSrc;

layout(set = 3, binding = 0) uniform Ui2dFragUbo
{
    vec4 texInfo;
};

layout(location = 0) out vec4 FragColor;

void main()
{
    vec2 uv = vUv;
    if (texInfo.z > 0.5)
    {
        vec2 texel = vUv * texInfo.xy;
        vec2 fw = max(fwidth(texel), vec2(1e-5));
        vec2 seam = floor(texel + 0.5);
        vec2 delta = clamp((texel - seam) / fw, -0.5, 0.5);
        uv = (seam + delta) / texInfo.xy;
    }
    FragColor = vCol * texture(texSrc, uv);
}
