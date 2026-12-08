#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

namespace psx::test
{
namespace
{
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

struct QuadSpec
{
    bool is_polygon = true;
    int x0 = 0;
    int x1 = 0;
    int u0 = 0;
    int u1 = 0;
    int u_min = 0;
    int u_max = 0;
    int expected_lo = 0;
    int expected_hi = 0;
};

int SampleTexelX(const QuadSpec& q, int sub_x, int scale)
{
    const float half_pixel = 0.5F / static_cast<float>(scale);
    const float shift = q.is_polygon ? half_pixel : 0.0F;
    const float vx0 = static_cast<float>(q.x0) + shift;
    const float vx1 = static_cast<float>(q.x1) + shift;
    const float vu0 = static_cast<float>(q.u0) + shift - half_pixel;
    const float vu1 = static_cast<float>(q.u1) + shift - half_pixel;

    const float px = (static_cast<float>(sub_x) + 0.5F) / static_cast<float>(scale);
    const float t = (px - vx0) / (vx1 - vx0);
    const float raw_u = vu0 + (t * (vu1 - vu0));
    const float dudx = (vu1 - vu0) / ((vx1 - vx0) * static_cast<float>(scale));

    float stable_u = raw_u + (1.0F / 512.0F);
    if (q.is_polygon && scale > 1)
    {
        const float max_fix = static_cast<float>(scale - 1) / static_cast<float>(scale);
        const float neg_step = std::max(-dudx, 0.0F);
        stable_u += std::min(static_cast<float>(scale - 1) * neg_step, max_fix);
    }

    const int nearest = static_cast<int>(std::floor(stable_u));
    const int clamped = std::clamp(nearest, q.u_min, q.u_max);
    return clamped & 255;
}

void VerifyQuadCoverage(const QuadSpec& q, int scale)
{
    const float half_pixel = 0.5F / static_cast<float>(scale);
    const float shift = q.is_polygon ? half_pixel : 0.0F;
    const float vx0 = static_cast<float>(q.x0) + shift;
    const float vx1 = static_cast<float>(q.x1) + shift;

    const int first_sub = static_cast<int>(std::ceil((vx0 * static_cast<float>(scale)) - 0.5F));
    const int last_sub = static_cast<int>(std::ceil((vx1 * static_cast<float>(scale)) - 0.5F)) - 1;

    bool hit_lo = false;
    bool hit_hi = false;
    for (int sub_x = first_sub; sub_x <= last_sub; ++sub_x)
    {
        const int texel = SampleTexelX(q, sub_x, scale);
        CHECK(texel >= q.expected_lo && texel <= q.expected_hi);
        if (texel == q.expected_lo)
        {
            hit_lo = true;
        }
        if (texel == q.expected_hi)
        {
            hit_hi = true;
        }
    }
    CHECK(hit_lo);
    CHECK(hit_hi);
}

void TestPolyFt4ModesAndSprt()
{
    const std::array<QuadSpec, 7> cases = {{
        {true, 10, 26, 32, 48, 32, 48, 32, 47},
        {true, 10, 26, 47, 31, 31, 47, 32, 47},
        {true, 10, 26, 0, 16, 0, 16, 0, 15},
        {true, 10, 26, 15, -1, 0, 15, 0, 15},
        {true, 10, 42, 32, 48, 32, 48, 32, 47},
        {true, 10, 42, 47, 32, 32, 47, 32, 47},
        {false, 10, 26, 32, 48, 32, 47, 32, 47},
    }};

    for (const int scale : {1, 4})
    {
        for (const QuadSpec& q : cases)
        {
            VerifyQuadCoverage(q, scale);
        }
    }
}

void TestWrappedPanelCapUv()
{
    const QuadSpec cap{true, 254, 258, 254, 258, 254, 258, 0, 255};
    for (const int scale : {1, 4})
    {
        std::array<bool, 4> seen{};
        const int first_sub = 254 * scale;
        const int last_sub = (258 * scale) - 1;
        for (int sub_x = first_sub; sub_x <= last_sub; ++sub_x)
        {
            const int texel = SampleTexelX(cap, sub_x, scale);
            const int rel = (texel - 254) & 255;
            CHECK(rel >= 0 && rel < 4);
            if (rel >= 0 && rel < 4)
            {
                seen[static_cast<std::size_t>(rel)] = true;
            }
        }
        CHECK(seen[0] && seen[1] && seen[2] && seen[3]);
    }
}

} // namespace
} // namespace psx::test

int main()
{
    psx::test::TestPolyFt4ModesAndSprt();
    psx::test::TestWrappedPanelCapUv();
    if (psx::test::g_failures != 0)
    {
        std::fprintf(stderr, "gpu_uv_sampling_test: %d failure(s)\n", psx::test::g_failures);
        return 1;
    }
    return 0;
}
