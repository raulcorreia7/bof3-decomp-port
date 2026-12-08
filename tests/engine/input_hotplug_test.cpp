#include "engine/input_state.h"

#include "psx/host_platform.h"

#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>

#define CHECK(expr) ::engine::test::Check((expr), #expr, __FILE__, __LINE__)

namespace engine::test
{
namespace
{
constexpr int kFrames = 120;
constexpr int kAttachFrame = 30;
constexpr int kDetachFrame = 90;
constexpr std::uint64_t kFrameBudgetNs = 2'000'000U;
constexpr std::uint64_t kNsPerUs = 1'000U;
int g_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

SDL_JoystickID AttachVirtualPad()
{
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "Hotplug Test Pad";
    return SDL_AttachVirtualJoystick(&desc);
}

void TestHotplugKeepsFramesWithinBudget()
{
    InputManager input;
    input.Install({});
    const int base = input.ConnectedGamepadCount();

    SDL_JoystickID id = 0;
    std::uint64_t worst_ns = 0U;
    std::uint64_t attach_ns = 0U;
    int frames = 0;
    bool seen = false;
    for (int frame = 0; frame < kFrames; ++frame)
    {
        if (frame == kAttachFrame)
        {
            id = AttachVirtualPad();
            CHECK(id != 0);
        }
        if (frame == kDetachFrame)
        {
            CHECK(SDL_DetachVirtualJoystick(id));
        }
        const std::uint64_t t0 = SDL_GetTicksNS();
        psx::PollHostEvents();
        (void)input.PollRouter();
        const std::uint64_t dt = SDL_GetTicksNS() - t0;
        worst_ns = std::max(worst_ns, dt);
        if (!seen && input.ConnectedGamepadCount() > base)
        {
            seen = true;
            attach_ns = dt;
        }
        ++frames;
    }

    std::printf("pad frame %llu us, worst frame %llu us, budget %llu us\n",
                static_cast<unsigned long long>(attach_ns / kNsPerUs),
                static_cast<unsigned long long>(worst_ns / kNsPerUs),
                static_cast<unsigned long long>(kFrameBudgetNs / kNsPerUs));
    CHECK(frames == kFrames);
    CHECK(seen);
    CHECK(input.ConnectedGamepadCount() == base);
    CHECK(worst_ns < kFrameBudgetNs);
    input.Close();
}

} // namespace
} // namespace engine::test

int main()
{
    engine::test::TestHotplugKeepsFramesWithinBudget();
    SDL_Quit();
    return engine::test::g_failures == 0 ? 0 : 1;
}
