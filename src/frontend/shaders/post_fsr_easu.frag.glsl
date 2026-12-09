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

float FsrLuma(vec3 c)
{
    return 0.5 * c.g + 0.25 * (c.r + c.b);
}

vec3 FetchTexel(vec2 coord, vec2 minTexel, vec2 maxTexel)
{
    return texture(texSrc, clamp(coord, minTexel, maxTexel) / texSize.xy).rgb;
}

void AccumDir(inout vec2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE)
{
    float dc = max(abs(lD - lC), abs(lC - lB));
    float dirX = lD - lB;
    dir.x += dirX * w;
    float lenX = clamp(abs(dirX) / max(dc, 1e-4), 0.0, 1.0);
    lenX *= lenX;
    len += lenX * w;

    float dV = max(abs(lE - lC), abs(lC - lA));
    float dirY = lE - lA;
    dir.y += dirY * w;
    float lenY = clamp(abs(dirY) / max(dV, 1e-4), 0.0, 1.0);
    lenY *= lenY;
    len += lenY * w;
}

void FsrTap(inout vec3 aC, inout float aW, vec2 off, vec2 dir, vec2 len, float lob, float clp, vec3 c)
{
    vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x)));
    v *= len;
    float d2 = min(dot(v, v), clp);
    float wB = (0.4 * d2 - 1.0);
    float wA = lob * d2 - 1.0;
    wB *= wB;
    wA *= wA;
    wB = (25.0 / 16.0) * wB - (25.0 / 16.0 - 1.0);
    float w = wB * wA;
    aC += c * w;
    aW += w;
}

void main()
{
    vec2 minTexel = srcRect.xy + 0.5;
    vec2 maxTexel = srcRect.xy + srcRect.zw - 0.5;
    vec2 pp = srcRect.xy + vUv * srcRect.zw - 0.5;
    vec2 fp = floor(pp);
    vec2 f = pp - fp;
    vec2 base = fp + 0.5;

    vec3 b = FetchTexel(base + vec2( 0.0, -1.0), minTexel, maxTexel);
    vec3 c = FetchTexel(base + vec2( 1.0, -1.0), minTexel, maxTexel);
    vec3 e = FetchTexel(base + vec2(-1.0,  0.0), minTexel, maxTexel);
    vec3 f0 = FetchTexel(base + vec2( 0.0,  0.0), minTexel, maxTexel);
    vec3 g = FetchTexel(base + vec2( 1.0,  0.0), minTexel, maxTexel);
    vec3 h = FetchTexel(base + vec2( 2.0,  0.0), minTexel, maxTexel);
    vec3 i = FetchTexel(base + vec2(-1.0,  1.0), minTexel, maxTexel);
    vec3 j = FetchTexel(base + vec2( 0.0,  1.0), minTexel, maxTexel);
    vec3 k = FetchTexel(base + vec2( 1.0,  1.0), minTexel, maxTexel);
    vec3 l = FetchTexel(base + vec2( 2.0,  1.0), minTexel, maxTexel);
    vec3 n = FetchTexel(base + vec2( 0.0,  2.0), minTexel, maxTexel);
    vec3 o = FetchTexel(base + vec2( 1.0,  2.0), minTexel, maxTexel);

    float lb = FsrLuma(b); float lc = FsrLuma(c);
    float le = FsrLuma(e); float lf = FsrLuma(f0); float lg = FsrLuma(g); float lh = FsrLuma(h);
    float li = FsrLuma(i); float lj = FsrLuma(j); float lk = FsrLuma(k); float ll = FsrLuma(l);
    float ln = FsrLuma(n); float lo = FsrLuma(o);

    vec2 dir = vec2(0.0);
    float len = 0.0;
    AccumDir(dir, len, (1.0 - f.x) * (1.0 - f.y), lb, le, lf, lg, lj);
    AccumDir(dir, len, f.x * (1.0 - f.y), lc, lf, lg, lh, lk);
    AccumDir(dir, len, (1.0 - f.x) * f.y, lf, li, lj, lk, ln);
    AccumDir(dir, len, f.x * f.y, lg, lj, lk, ll, lo);

    float dirLen2 = dot(dir, dir);
    if (dirLen2 < 1e-6)
    {
        dir = vec2(1.0, 0.0);
    }
    else
    {
        dir *= inversesqrt(dirLen2);
    }

    len = len * 0.5;
    len *= len;
    float stretch = (dir.x * dir.x + dir.y * dir.y) / max(abs(dir.x), abs(dir.y));
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = 1.0 / lob;

    vec3 min4 = min(min(f0, g), min(j, k));
    vec3 max4 = max(max(f0, g), max(j, k));

    vec3 aC = vec3(0.0);
    float aW = 0.0;
    FsrTap(aC, aW, vec2( 0.0, -1.0) - f, dir, len2, lob, clp, b);
    FsrTap(aC, aW, vec2( 1.0, -1.0) - f, dir, len2, lob, clp, c);
    FsrTap(aC, aW, vec2(-1.0,  0.0) - f, dir, len2, lob, clp, e);
    FsrTap(aC, aW, vec2( 0.0,  0.0) - f, dir, len2, lob, clp, f0);
    FsrTap(aC, aW, vec2( 1.0,  0.0) - f, dir, len2, lob, clp, g);
    FsrTap(aC, aW, vec2( 2.0,  0.0) - f, dir, len2, lob, clp, h);
    FsrTap(aC, aW, vec2(-1.0,  1.0) - f, dir, len2, lob, clp, i);
    FsrTap(aC, aW, vec2( 0.0,  1.0) - f, dir, len2, lob, clp, j);
    FsrTap(aC, aW, vec2( 1.0,  1.0) - f, dir, len2, lob, clp, k);
    FsrTap(aC, aW, vec2( 2.0,  1.0) - f, dir, len2, lob, clp, l);
    FsrTap(aC, aW, vec2( 0.0,  2.0) - f, dir, len2, lob, clp, n);
    FsrTap(aC, aW, vec2( 1.0,  2.0) - f, dir, len2, lob, clp, o);

    vec3 outCol = clamp(aC / max(aW, 1e-5), min4, max4);
    FragColor = vec4(outCol, 1.0);
}
