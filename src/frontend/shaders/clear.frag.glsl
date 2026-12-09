#version 450

layout(location = 0) in vec4 clearColor;
layout(location = 0) out vec4 FragColor;

void main()
{
    FragColor = clearColor;
}
