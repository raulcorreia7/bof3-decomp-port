#include "psx/pad_bits.h"

#include "engine/input.h"
#include "engine/input_sdl.h"
#include "engine/keybindings.h"
#include "frontend/host.h"
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <array>
#include <cstddef>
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
constexpr int kBurstCount = 2;
constexpr float kSamplePollUs = 12.5F;
constexpr std::uint64_t kFrameBudgetNs = 8'000'000U;
constexpr std::uint64_t kNsPerUs = 1'000U;
int s_failures = 0;

void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++s_failures;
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

void TestFakeInputSeam()
{
    CFakeInput fake;
    IInput& input = fake;
    input.Install({});

    PadDeviceState pad{};
    pad.buttons[static_cast<std::size_t>(PadToken::South)] = true;
    fake.SetConnectedGamepads(1);
    fake.SetLastGamepadPollUs(kSamplePollUs);
    fake.SetGamepadState(pad);

    CHECK(input.ConnectedGamepadCount() == 1);
    CHECK(input.LastGamepadPollUs() == kSamplePollUs);

    fake.SuppressHeld(0U, pad);
    CHECK((input.PollRouter().game_pad & psx::PadBit::kCross) == 0U);

    fake.SetGamepadState(PadDeviceState{});
    (void)input.PollRouter();
    fake.SetGamepadState(pad);
    CHECK((input.PollRouter().game_pad & psx::PadBit::kCross) != 0U);

    input.SetLayer(InputLayer::Overlay);
    CHECK((input.PollRouter().game_pad & psx::PadBit::kCross) == 0U);

    input.SetLayer(InputLayer::Game);
    fake.SetFocused(false);
    CHECK((input.PollRouter().game_pad & psx::PadBit::kCross) == 0U);

    input.Close();
    CHECK(input.ConnectedGamepadCount() == 0);
}

void TestHotplugKeepsFramesWithinBudget()
{
    CSDLInput input;
    input.Install({});
    const int base = input.ConnectedGamepadCount();

    SDL_JoystickID id = 0;
    std::uint64_t worst_ns = 0U;
    std::uint64_t attach_ns = 0U;
    int worst_frame = -1;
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
        if (dt > worst_ns)
        {
            worst_ns = dt;
            worst_frame = frame;
        }
        if (!seen && input.ConnectedGamepadCount() > base)
        {
            seen = true;
            attach_ns = dt;
        }
        ++frames;
    }

    std::printf("pad frame %llu us, worst frame %llu us (#%d), budget %llu us\n",
                static_cast<unsigned long long>(attach_ns / kNsPerUs),
                static_cast<unsigned long long>(worst_ns / kNsPerUs), worst_frame,
                static_cast<unsigned long long>(kFrameBudgetNs / kNsPerUs));
    CHECK(frames == kFrames);
    CHECK(seen);
    CHECK(input.ConnectedGamepadCount() == base);
    CHECK(worst_ns < kFrameBudgetNs);
    input.Close();
}

void TestCoalescedAndPacedHotplug()
{
    CSDLInput input;
    input.Install({});
    const int base = input.ConnectedGamepadCount();

    const SDL_JoystickID transient = AttachVirtualPad();
    CHECK(transient != 0);
    CHECK(SDL_DetachVirtualJoystick(transient));
    psx::PollHostEvents();
    (void)input.PollRouter();
    CHECK(input.ConnectedGamepadCount() == base);

    if (base + kBurstCount <= static_cast<int>(IInput::kMaxGamepads))
    {
        std::array<SDL_JoystickID, kBurstCount> ids{};
        for (SDL_JoystickID& id : ids)
        {
            id = AttachVirtualPad();
            CHECK(id != 0);
        }
        psx::PollHostEvents();
        (void)input.PollRouter();
        CHECK(input.ConnectedGamepadCount() == base + 1);
        (void)input.PollRouter();
        CHECK(input.ConnectedGamepadCount() == base + kBurstCount);
        for (const SDL_JoystickID id : ids)
        {
            CHECK(SDL_DetachVirtualJoystick(id));
        }
        psx::PollHostEvents();
        (void)input.PollRouter();
        CHECK(input.ConnectedGamepadCount() == base);
    }
    input.Close();
}

} // namespace

int RunInputHotplugTest()
{
    TestFakeInputSeam();
    TestHotplugKeepsFramesWithinBudget();
    TestCoalescedAndPacedHotplug();
    SDL_Quit();
    return s_failures == 0 ? 0 : 1;
}

} // namespace engine::test

int main()
{
    return engine::test::RunInputHotplugTest();
}
