#version 450

layout(location = 0) in vec2 vUv;

layout(set = 2, binding = 0) uniform sampler2D texEdges;

layout(set = 3, binding = 0) uniform PostUbo
{
    vec4 srcRect;
    vec4 texSize;
    vec4 params;
};

layout(location = 0) out vec4 FragColor;

vec2 SampleEdge(vec2 pos, vec2 minTexel, vec2 maxTexel)
{
    return texture(texEdges, clamp(pos, minTexel, maxTexel) / texSize.xy).rg;
}

float SearchEdgeRun(vec2 origin, vec2 dir, int channel, vec2 minTexel, vec2 maxTexel)
{
    float dist = 0.0;
    for (int i = 1; i <= 16; ++i)
    {
        vec2 e = SampleEdge(origin + dir * float(i), minTexel, maxTexel);
        float val = (channel == 0) ? e.r : e.g;
        if (val < 0.5)
        {
            break;
        }
        dist = float(i);
    }
    return dist;
}

vec2 ComputeCrossingArea(float d1, float d2, float cross1, float cross2)
{
    float total = d1 + d2 + 1.0;
    bool c1 = cross1 > 0.5;
    bool c2 = cross2 > 0.5;
    if (!c1 && !c2)
    {
        return vec2(0.0);
    }
    if (c1 && c2)
    {
        float pos = (d1 + 0.5) / total;
        if (pos < 0.5)
        {
            return vec2(0.5 - pos, 0.0);
        }
        return vec2(0.0, pos - 0.5);
    }
    float dist = c1 ? d1 : d2;
    float frac = max(0.0, 0.5 - (dist + 0.5) / (2.0 * total));
    return c1 ? vec2(frac, 0.0) : vec2(0.0, frac);
}

void main()
{
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 pos = srcRect.xy + vUv * srcRect.zw;

    vec2 e = SampleEdge(pos, minTexel, maxTexel);
    vec4 weights = vec4(0.0);

    if (e.g > 0.5)
    {
        float dLeft = SearchEdgeRun(pos, vec2(-1.0, 0.0), 1, minTexel, maxTexel);
        float dRight = SearchEdgeRun(pos, vec2(1.0, 0.0), 1, minTexel, maxTexel);
        float cLeftUp = SampleEdge(pos + vec2(-dLeft, -1.0), minTexel, maxTexel).r;
        float cLeftDn = SampleEdge(pos + vec2(-dLeft,  0.0), minTexel, maxTexel).r;
        float cRightUp = SampleEdge(pos + vec2(dRight + 1.0, -1.0), minTexel, maxTexel).r;
        float cRightDn = SampleEdge(pos + vec2(dRight + 1.0,  0.0), minTexel, maxTexel).r;
        vec2 wUp = ComputeCrossingArea(dLeft, dRight, cLeftUp, cRightUp);
        vec2 wDn = ComputeCrossingArea(dLeft, dRight, cLeftDn, cRightDn);
        weights.r = clamp(wUp.x + wDn.y, 0.0, 0.5);
        weights.g = clamp(wDn.x + wUp.y, 0.0, 0.5);
    }

    if (e.r > 0.5)
    {
        float dUp = SearchEdgeRun(pos, vec2(0.0, -1.0), 0, minTexel, maxTexel);
        float dDn = SearchEdgeRun(pos, vec2(0.0,  1.0), 0, minTexel, maxTexel);
        float cUpL = SampleEdge(pos + vec2(-1.0, -dUp), minTexel, maxTexel).g;
        float cUpR = SampleEdge(pos + vec2( 0.0, -dUp), minTexel, maxTexel).g;
        float cDnL = SampleEdge(pos + vec2(-1.0, dDn + 1.0), minTexel, maxTexel).g;
        float cDnR = SampleEdge(pos + vec2( 0.0, dDn + 1.0), minTexel, maxTexel).g;
        vec2 wL = ComputeCrossingArea(dUp, dDn, cUpL, cDnL);
        vec2 wR = ComputeCrossingArea(dUp, dDn, cUpR, cDnR);
        weights.b = clamp(wL.x + wR.y, 0.0, 0.5);
        weights.a = clamp(wR.x + wL.y, 0.0, 0.5);
    }

    FragColor = weights;
}
