#version 450

layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec4 aCol;

layout(set = 1, binding = 0) uniform Ui2dUbo
{
    vec2 scale;
    vec2 translate;
};

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vCol;

void main()
{
    vUv = aUv;
    vCol = aCol;
    gl_Position = vec4((aPos * scale) + translate, 0.0, 1.0);
}
