#version 450

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vCol;

layout(set = 2, binding = 0) uniform sampler2D texSrc;

layout(location = 0) out vec4 FragColor;

void main()
{
    FragColor = vCol * texture(texSrc, vUv);
}
