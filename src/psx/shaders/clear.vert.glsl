#version 450

layout(location = 0) in ivec2 pos;
layout(location = 1) in vec4 color;

layout(set = 1, binding = 0) uniform ClearUbo
{
    vec2 targetSize;
    vec2 pad;
};

layout(location = 0) out vec4 clearColor;

void main()
{
    float x = (float(pos.x) / (targetSize.x * 0.5)) - 1.0;
    float y = (float(pos.y) / (targetSize.y * 0.5)) - 1.0;
    gl_Position = vec4(x, -y, 0.0, 1.0);
    clearColor = vec4(color.rgb, 0.0);
}
