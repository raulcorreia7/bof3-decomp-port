#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/saves.h"
#include "engine/ui/nav.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#define CHECK(expr) ::engine::overlay_test::Check((expr), #expr, __FILE__, __LINE__)

namespace engine::overlay_test
{
namespace
{
int g_failures = 0;

constexpr float kDisplayW = 1280.0F;
constexpr float kDisplayH = 800.0F;
constexpr float kFrameDt = 1.0F / 60.0F;
constexpr float kStickFull = 0.9F;
constexpr float kStickDiag = 0.75F;
constexpr float kRailRowHeight = 40.0F;
constexpr int kSettleFrames = 3;
constexpr int kRadialResume = 0;
constexpr int kRadialQuickSave = 1;
constexpr int kRadialQuickLoad = 2;
constexpr int kRadialRewind = 3;
constexpr int kRadialFastForward = 4;
constexpr int kRadialScreenshot = 5;
constexpr int kRadialSettings = 6;
constexpr int kRadialControls = 7;

enum class InputSource : std::uint8_t
{
    Dpad,
    LeftStick,
    Arrows,
};

enum class NavStep : std::uint8_t
{
    None,
    Up,
    Down,
    Left,
    Right,
    Confirm,
};

void Check(bool ok, const char* what, const char* file, int line)
{
    if (ok)
    {
        return;
    }
    std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
    ++g_failures;
}

struct HeadlessImGui
{
    ImGuiContext* ctx = nullptr;

    HeadlessImGui()
    {
        ctx = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(kDisplayW, kDisplayH);
        io.DeltaTime = kFrameDt;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        io.BackendFlags |= ImGuiBackendFlags_HasGamepad | ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();
    }

    ~HeadlessImGui()
    {
        if (ctx != nullptr)
        {
            ImGui::DestroyContext(ctx);
        }
    }

    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

float SignedAxis(bool neg, bool pos, float mag)
{
    if (pos)
    {
        return mag;
    }
    if (neg)
    {
        return -mag;
    }
    return 0.0F;
}

PadDeviceState MakePadForStep(InputSource src, NavStep step)
{
    PadDeviceState pad{};
    if (src == InputSource::Dpad)
    {
        pad.buttons[static_cast<std::size_t>(PadToken::DpadUp)] = (step == NavStep::Up);
        pad.buttons[static_cast<std::size_t>(PadToken::DpadDown)] = (step == NavStep::Down);
        pad.buttons[static_cast<std::size_t>(PadToken::DpadLeft)] = (step == NavStep::Left);
        pad.buttons[static_cast<std::size_t>(PadToken::DpadRight)] = (step == NavStep::Right);
    }
    else if (src == InputSource::LeftStick)
    {
        pad.left_y = SignedAxis(step == NavStep::Up, step == NavStep::Down, kStickFull);
        pad.left_x = SignedAxis(step == NavStep::Left, step == NavStep::Right, kStickFull);
    }
    if (src != InputSource::Arrows)
    {
        pad.buttons[static_cast<std::size_t>(PadToken::South)] = (step == NavStep::Confirm);
    }
    return pad;
}

void FeedStep(ImGuiIO& io, InputSource src, NavStep step)
{
    if (src == InputSource::Arrows)
    {
        io.AddKeyEvent(ImGuiKey_UpArrow, step == NavStep::Up);
        io.AddKeyEvent(ImGuiKey_DownArrow, step == NavStep::Down);
        io.AddKeyEvent(ImGuiKey_LeftArrow, step == NavStep::Left);
        io.AddKeyEvent(ImGuiKey_RightArrow, step == NavStep::Right);
        io.AddKeyEvent(ImGuiKey_Enter, step == NavStep::Confirm);
        return;
    }
    FeedPadNavToImGui(io, MakePadForStep(src, step));
}

template <typename DrawFn>
ImGuiID RunMenuFrame(ImGuiIO& io, InputSource src, NavStep step, bool focus_first, DrawFn&& draw)
{
    io.DeltaTime = kFrameDt;
    FeedStep(io, src, step);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(kDisplayW, kDisplayH), ImGuiCond_Always);
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
    ImGuiID focused_id = 0U;
    if (ImGui::Begin("##shell", nullptr, kFlags))
    {
        if (ImGui::BeginChild("##content", ImVec2(0.0F, 0.0F), ImGuiChildFlags_NavFlattened))
        {
            if (focus_first)
            {
                ImGui::SetKeyboardFocusHere();
            }
            draw();
            focused_id = ImGui::GetFocusID();
        }
        ImGui::EndChild();
    }
    ImGui::End();
    ImGui::Render();
    return focused_id;
}

struct VideoTrace
{
    std::vector<ImGuiID> focus_ids;
    int aspect_mode = 0;
    unsigned internal_res = 0U;
};

VideoTrace RunVideoSequence(InputSource src)
{
    HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    UiFonts fonts{};
    Settings settings{};
    VideoTrace trace{};
    auto draw = [&]() { (void)DrawVideoSettingsView(fonts, settings); };

    (void)RunMenuFrame(io, src, NavStep::None, true, draw);
    for (int i = 0; i < kSettleFrames; ++i)
    {
        (void)RunMenuFrame(io, src, NavStep::None, false, draw);
    }
    trace.focus_ids.push_back(RunMenuFrame(io, src, NavStep::None, false, draw));

    constexpr std::array<NavStep, 5> kSteps = {
        NavStep::Down, NavStep::Down, NavStep::Right, NavStep::Up, NavStep::Right,
    };
    for (const NavStep step : kSteps)
    {
        (void)RunMenuFrame(io, src, step, false, draw);
        (void)RunMenuFrame(io, src, NavStep::None, false, draw);
        trace.focus_ids.push_back(RunMenuFrame(io, src, NavStep::None, false, draw));
    }
    trace.aspect_mode = settings.aspect_mode;
    trace.internal_res = settings.internal_res;
    return trace;
}

void CheckVideoMenuNavParity()
{
    const VideoTrace dpad = RunVideoSequence(InputSource::Dpad);
    const VideoTrace stick = RunVideoSequence(InputSource::LeftStick);
    const VideoTrace arrows = RunVideoSequence(InputSource::Arrows);

    CHECK(dpad.focus_ids.size() == stick.focus_ids.size());
    CHECK(dpad.focus_ids == stick.focus_ids);
    CHECK(dpad.focus_ids == arrows.focus_ids);
    CHECK(dpad.focus_ids[0] != 0U);
    CHECK(dpad.focus_ids[1] != dpad.focus_ids[0]);
    CHECK(dpad.focus_ids[2] != dpad.focus_ids[1]);
    CHECK(dpad.aspect_mode == 1);
    CHECK(stick.aspect_mode == 1);
    CHECK(arrows.aspect_mode == 1);
    CHECK(dpad.internal_res == 2U);
    CHECK(stick.internal_res == 2U);
    CHECK(arrows.internal_res == 2U);
}

struct SaveTrace
{
    ImGuiID initial_focus = 0U;
    ImGuiID after_right = 0U;
    int save_req = 0;
};

SaveTrace RunSaveStatesSequence(InputSource src)
{
    HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    UiFonts fonts{};
    std::array<SaveSlotCard, kSaveStateSlotCount> slots{};
    for (int i = 0; i < kSaveStateSlotCount; ++i)
    {
        slots[static_cast<std::size_t>(i)].summary.slot = i + 1;
    }
    int active_slot = 1;
    int save_req = 0;
    int load_req = 0;
    int del_req = 0;
    auto draw = [&]()
    { DrawSaveStatesView(fonts, slots, active_slot, save_req, load_req, del_req); };

    SaveTrace trace{};
    (void)RunMenuFrame(io, src, NavStep::None, true, draw);
    (void)RunMenuFrame(io, src, NavStep::None, false, draw);
    trace.initial_focus = RunMenuFrame(io, src, NavStep::None, false, draw);

    (void)RunMenuFrame(io, src, NavStep::Right, false, draw);
    (void)RunMenuFrame(io, src, NavStep::None, false, draw);
    trace.after_right = RunMenuFrame(io, src, NavStep::None, false, draw);

    (void)RunMenuFrame(io, src, NavStep::Confirm, false, draw);
    (void)RunMenuFrame(io, src, NavStep::None, false, draw);
    trace.save_req = save_req;
    return trace;
}

void CheckSaveStatesNavParity()
{
    const SaveTrace dpad = RunSaveStatesSequence(InputSource::Dpad);
    const SaveTrace stick = RunSaveStatesSequence(InputSource::LeftStick);
    const SaveTrace arrows = RunSaveStatesSequence(InputSource::Arrows);

    CHECK(dpad.initial_focus != 0U);
    CHECK(dpad.after_right != dpad.initial_focus);
    CHECK(dpad.initial_focus == stick.initial_focus);
    CHECK(dpad.initial_focus == arrows.initial_focus);
    CHECK(dpad.after_right == stick.after_right);
    CHECK(dpad.after_right == arrows.after_right);
    CHECK(dpad.save_req == 2);
    CHECK(stick.save_req == 2);
    CHECK(arrows.save_req == 2);
}

int SampleRadialHover(const OverlayNavInput& nav)
{
    HeadlessImGui imgui;
    UiFonts fonts{};
    RadialMenuState radial{.open = true};
    bool clicked = false;
    ImGui::NewFrame();
    DrawRadialQuickMenu(fonts, radial, nav.dir_x, nav.dir_y, clicked);
    ImGui::Render();
    return radial.hovered;
}

struct RadialCase
{
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    int expected = -1;
};

PadDeviceState MakeRadialStickPad(const RadialCase& c)
{
    const bool has_v = c.up || c.down;
    const bool has_h = c.left || c.right;
    const float mag = (has_v && has_h) ? kStickDiag : kStickFull;
    PadDeviceState stick{};
    stick.left_x = SignedAxis(c.left, c.right, mag);
    stick.left_y = SignedAxis(c.up, c.down, mag);
    return stick;
}

void CheckRadialNavParity()
{
    constexpr std::array<RadialCase, 8> kCases = {{
        {.up = true, .expected = kRadialResume},
        {.up = true, .right = true, .expected = kRadialQuickSave},
        {.right = true, .expected = kRadialQuickLoad},
        {.down = true, .right = true, .expected = kRadialRewind},
        {.down = true, .expected = kRadialFastForward},
        {.down = true, .left = true, .expected = kRadialScreenshot},
        {.left = true, .expected = kRadialSettings},
        {.up = true, .left = true, .expected = kRadialControls},
    }};
    for (const RadialCase& c : kCases)
    {
        PadDeviceState dpad{};
        dpad.buttons[static_cast<std::size_t>(PadToken::DpadUp)] = c.up;
        dpad.buttons[static_cast<std::size_t>(PadToken::DpadDown)] = c.down;
        dpad.buttons[static_cast<std::size_t>(PadToken::DpadLeft)] = c.left;
        dpad.buttons[static_cast<std::size_t>(PadToken::DpadRight)] = c.right;

        const PadDeviceState stick = MakeRadialStickPad(c);
        const OverlayKeyNav keys{.up = c.up, .down = c.down, .left = c.left, .right = c.right};

        const int h_dpad = SampleRadialHover(ResolveOverlayNav(dpad, OverlayKeyNav{}));
        const int h_stick = SampleRadialHover(ResolveOverlayNav(stick, OverlayKeyNav{}));
        const int h_keys = SampleRadialHover(ResolveOverlayNav(PadDeviceState{}, keys));
        CHECK(h_dpad == c.expected);
        CHECK(h_stick == c.expected);
        CHECK(h_keys == c.expected);
    }
}

void CheckRailAndToggleParity()
{
    auto run = [](InputSource src)
    {
        HeadlessImGui imgui;
        ImGuiIO& io = ImGui::GetIO();
        int active_tab = 0;
        bool flag = false;
        auto draw = [&]()
        {
            if (DrawRailItem("Tab A", active_tab == 0, kRailRowHeight))
            {
                active_tab = 0;
            }
            if (DrawRailItem("Tab B", active_tab == 1, kRailRowHeight))
            {
                active_tab = 1;
            }
            (void)DrawToggleRow("Toggle", nullptr, &flag);
        };
        (void)RunMenuFrame(io, src, NavStep::None, true, draw);
        (void)RunMenuFrame(io, src, NavStep::None, false, draw);
        (void)RunMenuFrame(io, src, NavStep::Down, false, draw);
        (void)RunMenuFrame(io, src, NavStep::None, false, draw);
        (void)RunMenuFrame(io, src, NavStep::Confirm, false, draw);
        (void)RunMenuFrame(io, src, NavStep::None, false, draw);
        (void)RunMenuFrame(io, src, NavStep::Down, false, draw);
        (void)RunMenuFrame(io, src, NavStep::None, false, draw);
        (void)RunMenuFrame(io, src, NavStep::Confirm, false, draw);
        (void)RunMenuFrame(io, src, NavStep::None, false, draw);
        return (active_tab == 1) && flag;
    };
    CHECK(run(InputSource::Dpad));
    CHECK(run(InputSource::LeftStick));
    CHECK(run(InputSource::Arrows));
}

void CheckOppositesAndFaceButtons()
{
    PadDeviceState opposed{};
    opposed.buttons[static_cast<std::size_t>(PadToken::DpadLeft)] = true;
    opposed.buttons[static_cast<std::size_t>(PadToken::DpadRight)] = true;
    opposed.buttons[static_cast<std::size_t>(PadToken::DpadUp)] = true;
    opposed.buttons[static_cast<std::size_t>(PadToken::DpadDown)] = true;
    opposed.buttons[static_cast<std::size_t>(PadToken::South)] = true;
    const OverlayNavInput nav = ResolveOverlayNav(opposed, OverlayKeyNav{.back = true});
    CHECK(!nav.left && !nav.right && !nav.up && !nav.down);
    CHECK(nav.dir_x == 0.0F && nav.dir_y == 0.0F);
    CHECK(nav.confirm && nav.back);
}

void CheckCImGuiNavTableAndTabs()
{
    static_assert(kUINavTable.size() == kUINavActionCount);
    for (std::size_t i = 0; i < kUINavActionCount; ++i)
    {
        const auto action = static_cast<UINavAction>(i);
        CHECK(kUINavTable[i].action == action);
        CHECK(CImGuiNav::PrimaryKey(action) != ImGuiKey_None);
        CHECK(CImGuiNav::AltKey(action) != ImGuiKey_None);
    }
    CHECK(CImGuiNav::TabStepDelta(true, false, false) == -1);
    CHECK(CImGuiNav::TabStepDelta(false, true, false) == 1);
    CHECK(CImGuiNav::TabStepDelta(true, true, false) == 0);
    CHECK(CImGuiNav::TabStepDelta(true, false, true) == 0);
}
} // namespace
} // namespace engine::overlay_test

namespace engine::test
{
int RunOverlayNavTest()
{
    overlay_test::CheckVideoMenuNavParity();
    overlay_test::CheckSaveStatesNavParity();
    overlay_test::CheckRailAndToggleParity();
    overlay_test::CheckRadialNavParity();
    overlay_test::CheckOppositesAndFaceButtons();
    overlay_test::CheckCImGuiNavTableAndTabs();

    if (overlay_test::g_failures != 0)
    {
        return 1;
    }
    std::printf("overlay nav tests: all passed\n");
    return 0;
}
} // namespace engine::test

int main()
{
    return engine::test::RunOverlayNavTest();
}
