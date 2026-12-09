#include "engine/input.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/ui/canvas.h"
#include "engine/ui/internal.h"
#include "engine/ui/menu.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "ui_raster.h"
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define CHECK(expr) ::engine::test::CheckMsg((expr), #expr, __FILE__, __LINE__)
#define CHECK_MSG(expr, msg) ::engine::test::CheckMsg((expr), (msg), __FILE__, __LINE__)

namespace engine::test
{
namespace
{
int s_failures = 0;

void CheckMsg(bool ok, const std::string& what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what.c_str());
        ++s_failures;
    }
}

struct Gui
{
    Gui()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280.0F, 720.0F);
        fonts = LoadUiFonts(io);
    }

    ~Gui() { ImGui::DestroyContext(); }

    Gui(const Gui&) = delete;
    Gui& operator=(const Gui&) = delete;

    static void Begin(ImVec2 size)
    {
        ImGui::GetIO().DisplaySize = size;
        ui_test::UploadTextures();
        ImGui::NewFrame();
    }

    static void End() { ImGui::Render(); }

    UiFonts fonts;
};

constexpr ui::NavMask kU = 1U << static_cast<unsigned>(ui::NavKey::Up);
constexpr ui::NavMask kD = 1U << static_cast<unsigned>(ui::NavKey::Down);
constexpr ui::NavMask kL = 1U << static_cast<unsigned>(ui::NavKey::Left);
constexpr ui::NavMask kR = 1U << static_cast<unsigned>(ui::NavKey::Right);
constexpr ui::NavMask kOk = 1U << static_cast<unsigned>(ui::NavKey::Confirm);
constexpr ui::NavMask kBack = 1U << static_cast<unsigned>(ui::NavKey::Back);

struct MenuFixture
{
    bool flag = false;
    int slider = 50;
    int choice = 0;
    int ran = 0;
    ui::Model model;

    MenuFixture()
    {
        model[0].name = "Game";
        model[0].rows.push_back(ui::Header("Common"));
        model[0].rows.push_back(ui::Action("Run", [this] { ++ran; }));
        model[0].rows.push_back(ui::Toggle("Flag", flag));
        model[0].rows.push_back(ui::Slider(
            "Level", 0, 100, 10, "%", [this] { return slider; }, [this](int v) { slider = v; }));
        model[0].rows.push_back(ui::Header("Advanced"));
        model[0].rows.push_back(ui::Choice(
            "Mode", {"A", "B", "C"}, [this] { return choice; }, [this](int v) { choice = v; }));
        model[0].rows.push_back(ui::Action("Last", [this] { ran += 10; }));
        for (std::size_t t = 1; t < model.size(); ++t)
        {
            model[t].name = "Tab" + std::to_string(t);
            model[t].rows.push_back(ui::Action("Only", [] {}));
            model[t].rows.push_back(ui::Action("Second", [] {}));
        }
    }
};

struct NavStep
{
    ui::NavMask keys;
    int times;
    int tab;
    int row;
    bool in_tabs;
    int slider;
    int choice;
    bool flag;
    ui::Result result;
};

void RunNavStep(const ui::Canvas& canvas, MenuFixture& fx, ui::MenuState& st, const NavStep& step,
                int index)
{
    ui::Result res = ui::Result::None;
    for (int i = 0; i < step.times; ++i)
    {
        res = ui::Update(canvas, fx.model, st, step.keys, ui::Mouse{});
        if (res == ui::Result::Close)
        {
            break;
        }
    }
    const std::string tag = "step " + std::to_string(index);
    CHECK_MSG(st.tab == step.tab, tag + " tab " + std::to_string(st.tab));
    CHECK_MSG(step.in_tabs == st.in_tabs, tag + " in_tabs");
    if (!st.in_tabs)
    {
        CHECK_MSG(st.focus[static_cast<std::size_t>(st.tab)] == step.row,
                  tag + " row " + std::to_string(st.focus[static_cast<std::size_t>(st.tab)]));
    }
    CHECK_MSG(fx.slider == step.slider, tag + " slider");
    CHECK_MSG(fx.choice == step.choice, tag + " choice");
    CHECK_MSG(fx.flag == step.flag, tag + " flag");
    CHECK_MSG(res == step.result, tag + " result");
}

void TestNavigation()
{
    Gui gui;
    Gui::Begin(ImVec2(1280.0F, 720.0F));
    const ui::Canvas canvas(ImGui::GetForegroundDrawList(),
                            ui::MakeFrame(ImVec2(1280.0F, 720.0F), 1.0F, {}), gui.fonts);
    MenuFixture fx;
    ui::MenuState st;
    st.focus.fill(0);
    using Res = ui::Result;
    const std::array<NavStep, 21> script = {{
        {kD, 1, 0, 2, false, 50, 0, false, Res::None},
        {kOk, 1, 0, 2, false, 50, 0, true, Res::Changed},
        {kD, 1, 0, 3, false, 50, 0, true, Res::None},
        {kR, 1, 0, 3, false, 60, 0, true, Res::Changed},
        {kL, 2, 0, 3, false, 40, 0, true, Res::Changed},
        {kD, 1, 0, 5, false, 40, 0, true, Res::None},
        {kR, 1, 0, 5, false, 40, 1, true, Res::Changed},
        {kR, 2, 0, 5, false, 40, 2, true, Res::None},
        {kD, 1, 0, 6, false, 40, 2, true, Res::None},
        {kR, 1, 0, 6, false, 40, 2, true, Res::None},
        {kL, 1, 0, 6, true, 40, 2, true, Res::None},
        {kD, 1, 1, 0, true, 40, 2, true, Res::None},
        {kR, 1, 1, 0, false, 40, 2, true, Res::None},
        {kD, 1, 1, 1, false, 40, 2, true, Res::None},
        {kL, 1, 1, 1, true, 40, 2, true, Res::None},
        {kU, 1, 0, 0, true, 40, 2, true, Res::None},
        {kR, 1, 0, 6, false, 40, 2, true, Res::None},
        {kU, 7, 0, 1, false, 40, 2, true, Res::None},
        {kBack, 1, 0, 1, true, 40, 2, true, Res::None},
        {kBack, 1, 0, 1, true, 40, 2, true, Res::Close},
        {kD, 1, 1, 1, true, 40, 2, true, Res::None},
    }};
    int n = 0;
    for (const NavStep& step : script)
    {
        RunNavStep(canvas, fx, st, step, n++);
    }
    Gui::End();
}

struct Size
{
    float w;
    float h;
    float dpi;
};

std::string Describe(const ui::ProbeItem& it)
{
    return it.name + " [" + std::to_string(it.rect.x0) + "," + std::to_string(it.rect.y0) + " " +
           std::to_string(it.rect.x1) + "," + std::to_string(it.rect.y1) + "]";
}

void CheckProbe(const ui::Probe& probe, const ui::Rect& window, const std::string& tag,
                bool regions_disjoint)
{
    constexpr float kSlack = 0.5F;
    const ui::Rect win{window.x0 - kSlack, window.y0 - kSlack, window.x1 + kSlack,
                       window.y1 + kSlack};
    CHECK_MSG(!probe.items.empty(), tag + " drew nothing");
    for (std::size_t i = 0; i < probe.items.size(); ++i)
    {
        const ui::ProbeItem& a = probe.items[i];
        CHECK_MSG(a.rect.Inside(win), tag + " outside window: " + Describe(a));
        for (std::size_t j = i + 1U; j < probe.items.size(); ++j)
        {
            const ui::ProbeItem& b = probe.items[j];
            const bool leaves = a.kind != ui::ProbeKind::Region && b.kind != ui::ProbeKind::Region;
            const bool regions = a.kind == ui::ProbeKind::Region && b.kind == ui::ProbeKind::Region;
            if (((leaves) || (regions && regions_disjoint)) && a.rect.Overlaps(b.rect))
            {
                CHECK_MSG(false, tag + " overlap: " + Describe(a) + " vs " + Describe(b));
            }
        }
    }
}

void CheckMenuLayoutMatrix(ImVec2 win, const ui::UiFrame& frame, const UiFonts& fonts,
                           const Keybindings& bindings, const std::string& size_tag)
{
    for (int tab = 0; tab < 4; ++tab)
    {
        for (int dialog = 0; dialog < 2; ++dialog)
        {
            Gui::Begin(win);
            ui::Probe probe;
            const ui::Canvas canvas(ImGui::GetForegroundDrawList(), frame, fonts, &probe);
            MenuFixture fx;
            ui::MenuState st;
            st.focus.fill(1);
            st.tab = tab;
            st.dialog = dialog != 0;
            st.dialog_text = "Restart the game from the beginning? Unsaved progress is lost.";
            ui::Draw(canvas, fx.model, st, ui::Device::PlayStation, bindings, 1.0F, "Menu");
            CheckProbe(probe, frame.Window(),
                       size_tag + " menu tab " + std::to_string(tab) +
                           (dialog != 0 ? " dialog" : ""),
                       false);
            Gui::End();
        }
    }
}

void CheckHudLayoutMatrix(ImVec2 win, const ui::UiFrame& frame, const UiFonts& fonts,
                          const RuntimeMetrics& metrics, const std::vector<OsdToast>& toasts,
                          const Keybindings& bindings, const std::string& size_tag)
{
    for (int level = 1; level <= 2; ++level)
    {
        for (int corner = 0; corner < 4; ++corner)
        {
            Gui::Begin(win);
            ui::Probe probe;
            const ui::Canvas canvas(ImGui::GetForegroundDrawList(), frame, fonts, &probe);
            RewindBarViewData rewind;
            rewind.frame_count = 50;
            rewind.cursor = 20;
            rewind.buffered_seconds = 12.0F;
            HudScene scene;
            scene.metrics = &metrics;
            scene.level = level;
            scene.corner = corner;
            scene.banner = true;
            scene.input_display = true;
            scene.fast_forward = true;
            scene.toasts = toasts;
            scene.rewind = &rewind;
            scene.bindings = &bindings;
            DrawHudScene(canvas, scene);
            CheckProbe(probe, frame.Window(),
                       size_tag + " hud level " + std::to_string(level) + " corner " +
                           std::to_string(corner),
                       true);
            Gui::End();
        }
    }
}

void TestLayoutMatrix()
{
    constexpr std::array<Size, 7> kSizes = {{
        {1280.0F, 720.0F, 1.0F},
        {3840.0F, 2160.0F, 1.0F},
        {3840.0F, 2160.0F, 2.0F},
        {640.0F, 360.0F, 1.0F},
        {480.0F, 270.0F, 1.0F},
        {900.0F, 300.0F, 1.0F},
        {420.0F, 760.0F, 1.0F},
    }};
    Gui gui;
    const Keybindings bindings = DefaultKeybindings();
    std::vector<OsdToast> toasts;
    toasts.push_back({"Saved to slot 1", theme::kAccent, 2.0F, 3.0F});
    toasts.push_back({"A rather long notification text that must be shortened to fit",
                      theme::kAccent, 2.0F, 3.0F});
    RuntimeMetrics metrics;
    metrics.warn_audio = true;
    for (const Size& sz : kSizes)
    {
        const ImVec2 win(sz.w, sz.h);
        const float pw = sz.h * 4.0F / 3.0F;
        const ui::Rect game{std::max(0.0F, (sz.w - pw) * 0.5F), 0.0F,
                            std::min(sz.w, (sz.w + pw) * 0.5F), sz.h};
        const ui::UiFrame frame = ui::MakeFrame(win, sz.dpi, game);
        const std::string size_tag = std::to_string(static_cast<int>(sz.w)) + "x" +
                                     std::to_string(static_cast<int>(sz.h)) + "@" +
                                     std::to_string(sz.dpi);
        CheckMenuLayoutMatrix(win, frame, gui.fonts, bindings, size_tag);
        CheckHudLayoutMatrix(win, frame, gui.fonts, metrics, toasts, bindings, size_tag);
    }
}

template <std::size_t N>
void CheckHintTable(const std::array<ui::HintSpec, N>& table, const Keybindings& bindings,
                    ui::Device device, const std::string& tag)
{
    for (const ui::HintSpec& h : table)
    {
        const std::vector<ui::Chip> chips = ui::HintChips(h, bindings, device);
        CHECK_MSG(!chips.empty() || h.action != InputAction::Count || h.literal != nullptr,
                  tag + " no chips for " + h.label);
        for (const ui::Chip& c : chips)
        {
            CHECK_MSG(!c.text.empty(), tag + " empty chip text for " + h.label);
        }
        if (h.action != InputAction::Count)
        {
            const std::vector<ui::Chip> want = ui::BindingChips(bindings, h.action, device);
            CHECK_MSG(chips.size() == want.size(), tag + " hint not from binding: " + h.label);
            for (std::size_t i = 0; i < std::min(chips.size(), want.size()); ++i)
            {
                CHECK_MSG(chips[i].text == want[i].text,
                          tag + " hint text differs from binding: " + h.label);
            }
        }
        else if (h.nav[0] != ui::NavKey::Count && device != ui::Device::Keyboard)
        {
            const ui::Chip want =
                ui::PadChip(device, ui::kNavBindings[static_cast<std::size_t>(h.nav[0])].pad);
            CHECK_MSG(chips[0].text == want.text, tag + " hint not from nav table: " + h.label);
        }
    }
}

void TestHintsAndGlyphs()
{
    struct Family
    {
        ui::Device device;
        bool colored;
    };

    constexpr std::array<Family, 4> kFamilies = {{
        {ui::Device::Keyboard, false},
        {ui::Device::PlayStation, true},
        {ui::Device::Xbox, true},
        {ui::Device::Switch, false},
    }};
    const Keybindings bindings = DefaultKeybindings();
    std::array<std::string, 4> confirm;
    std::array<std::string, 4> back;
    std::size_t i = 0;
    for (const Family& fam : kFamilies)
    {
        const std::string tag = "device " + std::to_string(static_cast<int>(fam.device));
        CheckHintTable(ui::kMenuHints, bindings, fam.device, tag);
        CheckHintTable(ui::kRewindHints, bindings, fam.device, tag);
        CheckHintTable(ui::kPauseHints, bindings, fam.device, tag);
        CheckHintTable(ui::kRadialHints, bindings, fam.device, tag);
        CheckHintTable(ui::kPickerHints, bindings, fam.device, tag);
        CheckHintTable(ui::kFatalHints, bindings, fam.device, tag);
        if (fam.device != ui::Device::Keyboard)
        {
            const ui::Chip south = ui::PadChip(fam.device, PadToken::South);
            const ui::Chip east = ui::PadChip(fam.device, PadToken::East);
            const ImU32 neutral = ui::PadChip(fam.device, PadToken::LeftShoulder).color;
            CHECK_MSG(south.text != east.text, tag + " face labels");
            CHECK_MSG((south.color != neutral) == fam.colored, tag + " face colour family");
            confirm[i] = south.text;
            back[i] = east.text;
        }
        ++i;
    }
    CHECK(confirm[1] != confirm[2]);
    CHECK(confirm[3] != back[3]);
    CHECK(back[1] != back[2]);
}

constexpr std::uint32_t Act(InputAction a)
{
    return 1U << static_cast<unsigned>(a);
}

struct RadialFrame
{
    bool held;
    std::uint32_t trigger;
    bool close = false;
};

struct RadialCase
{
    const char* name;
    std::vector<RadialFrame> frames;
    std::string modes;
};

char ModeChar(OverlayMode mode)
{
    if (mode == OverlayMode::Radial)
    {
        return 'R';
    }
    if (mode == OverlayMode::MainMenu)
    {
        return 'M';
    }
    return 'H';
}

std::string RunRadialCase(OverlayController& controller, const OverlayConfig& config,
                          const RadialCase& tc)
{
    controller.Install(config);
    std::string modes;
    for (const RadialFrame& f : tc.frames)
    {
        if (f.close)
        {
            overlay_detail::CloseAllMenus();
        }
        RouterOutput router;
        router.radial_held = f.held;
        router.shell_triggers = f.trigger;
        router.shell_active = f.held ? Act(InputAction::Radial) : 0U;
        controller.AfterVBlank(router, false, FrameSample{});
        modes += ModeChar(overlay_detail::Ov().mode);
    }
    controller.Close();
    return modes;
}

void TestRadialSequence()
{
    constexpr std::uint32_t kMenu = 1U << static_cast<unsigned>(InputAction::Menu);
    const RadialFrame off{false, 0U};
    const RadialFrame on{true, 0U};
    const RadialFrame chord{true, kMenu};
    const RadialFrame menu{false, kMenu};
    const RadialFrame close{true, 0U, true};
    const std::array<RadialCase, 5> cases = {{
        {"tap does not open", {on, on, off, off}, "HHHH"},
        {"hold opens once and release closes", {on, on, on, on, on, on, on, off, off}, "HHHHRRRHH"},
        {"menu chord never flickers into radial",
         {on, on, chord, on, on, on, on, on, on, on, off, off},
         "HHMMMMMMMMMM"},
        {"menu key alone", {off, menu, off, off}, "HMMM"},
        {"held through menu close stays hidden until re-press",
         {chord, on, on, close, on, on, on, on, on, on, off, on, on, on, on, on, on},
         "MMMHHHHHHHHHHHHRR"},
    }};
    Settings settings;
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.input = &input;
    for (const RadialCase& tc : cases)
    {
        const std::string modes = RunRadialCase(controller, config, tc);
        CHECK_MSG(modes == tc.modes.substr(0, modes.size()),
                  std::string(tc.name) + ": " + modes + " expected " + tc.modes);
    }
}

void Shot(const std::string& dir, const std::string& name, ImVec2 size)
{
    ImGui::Render();
    ui_test::UploadTextures();
    ui_test::Raster raster(static_cast<int>(size.x), static_cast<int>(size.y));
    raster.Draw(ImGui::GetDrawData());
    CHECK_MSG(raster.Save(dir + "/" + name + ".png"), "save " + name);
}

void TakeSizeScreenshots(const std::string& dir, const Size& sz, OverlayState& ov,
                         const UiFonts& fonts, const RuntimeMetrics& metrics,
                         const Keybindings& bindings)
{
    constexpr std::array<const char*, 4> kTabs = {"game", "display", "sound", "controls"};
    const ImVec2 win(sz.w, sz.h);
    const std::string tag =
        std::to_string(static_cast<int>(sz.w)) + "x" + std::to_string(static_cast<int>(sz.h));
    for (int t = 0; t < 4; ++t)
    {
        overlay_detail::OpenMenuOnTab(static_cast<OverlayTab>(t));
        ov.menu_alpha = 1.0F;
        Gui::Begin(win);
        overlay_detail::DrawMainMenuShell();
        Shot(dir, tag + "_menu_" + kTabs[static_cast<std::size_t>(t)], win);
    }
    overlay_detail::CloseAllMenus();
    overlay_detail::SetMode(OverlayMode::Radial);
    Gui::Begin(win);
    overlay_detail::DrawRadialMode();
    Shot(dir, tag + "_radial", win);
    overlay_detail::CloseAllMenus();
    const ui::UiFrame frame = ui::MakeFrame(win, 1.0F, {});
    std::vector<OsdToast> toasts = {{"Saved to slot 1", theme::kAccent, 2.0F, 3.0F}};
    for (int level = 1; level <= 2; ++level)
    {
        Gui::Begin(win);
        const ui::Canvas canvas(ImGui::GetForegroundDrawList(), frame, fonts);
        HudScene scene;
        scene.metrics = &metrics;
        scene.level = level;
        scene.corner = 1;
        scene.opacity = 60;
        scene.banner = level == 2;
        scene.toasts = toasts;
        scene.bindings = &bindings;
        DrawHudScene(canvas, scene);
        Shot(dir, tag + "_hud" + std::to_string(level), win);
    }
}

void TakeScreenshots(const std::string& dir)
{
    constexpr std::array<Size, 3> kSizes = {
        {{1280.0F, 720.0F, 1.0F}, {3840.0F, 2160.0F, 1.0F}, {640.0F, 360.0F, 1.0F}}};
    Gui gui;
    Settings settings;
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.input = &input;
    controller.Install(config);
    OverlayState& ov = overlay_detail::Ov();
    ov.fonts = gui.fonts;
    const Keybindings bindings = DefaultKeybindings();
    RuntimeMetrics metrics;
    metrics.summary.display_fps = 59.9F;
    metrics.summary.avg_ms = 16.7F;
    metrics.display_w = 320;
    metrics.display_h = 240;
    metrics.internal_res = 2;
    for (const Size& sz : kSizes)
    {
        TakeSizeScreenshots(dir, sz, ov, gui.fonts, metrics, bindings);
    }
    controller.Close();
}

}
}

int main()
{
    engine::test::TestNavigation();
    engine::test::TestLayoutMatrix();
    engine::test::TestHintsAndGlyphs();
    engine::test::TestRadialSequence();
    if (const char* dir = std::getenv("BOF3_UI_SHOTS"))
    {
        engine::test::TakeScreenshots(dir);
    }
    return engine::test::s_failures == 0 ? 0 : 1;
}
