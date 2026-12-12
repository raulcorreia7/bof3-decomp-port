#include "psx/disc.h"

#include "../test_util.h"
#include "core/rewind.h"
#include "engine/features.h"
#include "engine/input.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/settings_table.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/console.h"
#include "engine/ui/draw_backend.h"
#include "engine/ui/internal.h"
#include "engine/ui/menu.h"
#include "engine/ui/prompts.h"
#include "engine/ui/skin_atlas.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "machine/game.h"
#include "machine/ui_skin.h"
#include "ui_raster.h"
#include <SDL3/SDL_events.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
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
    Gui() : backend(std::make_unique<ui::Backend>()) { backend->InitHeadless(); }

    ~Gui()
    {
        if (backend)
        {
            backend->Shutdown();
        }
    }

    Gui(const Gui&) = delete;
    Gui& operator=(const Gui&) = delete;

    void Begin(ui::Vec2 size) const { backend->BeginFrame(size); }

    void End() const { backend->EndFrame(); }

    std::unique_ptr<ui::Backend> backend;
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
        for (std::size_t t = 1; std::cmp_less(t, model.tab_count); ++t)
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

void TestMouseHover()
{
    Gui gui;
    gui.Begin(ui::Vec2(1280.0F, 720.0F));
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(ui::Vec2(1280.0F, 720.0F), 1.0F, {}));
    MenuFixture fx;
    ui::MenuState st;
    st.focus.fill(0);
    (void)ui::Update(canvas, fx.model, st, 0U, ui::Mouse{});
    const ui::Layout lay = ui::ComputeLayout(canvas, fx.model, st);
    bool found = false;
    for (const ui::RowBox& b : lay.rows)
    {
        if (b.index != 6)
        {
            continue;
        }
        found = true;
        ui::Mouse m;
        m.pos = ui::Vec2((b.row.x0 + b.row.x1) * 0.5F, (b.row.y0 + b.row.y1) * 0.5F);
        (void)ui::Update(canvas, fx.model, st, 0U, m);
        CHECK_MSG(st.focus[0] == 6, "hover focuses the row under the mouse");
        m.clicked = true;
        (void)ui::Update(canvas, fx.model, st, 0U, m);
        CHECK_MSG(fx.ran == 10, "click runs the hovered row's action");
    }
    CHECK_MSG(found, "row 6 is laid out");
    const ui::Rect tab1 = lay.tabs[1];
    ui::Mouse over_tab;
    over_tab.pos = ui::Vec2((tab1.x0 + tab1.x1) * 0.5F, (tab1.y0 + tab1.y1) * 0.5F);
    (void)ui::Update(canvas, fx.model, st, 0U, over_tab);
    CHECK_MSG(st.tab == 1 && st.in_tabs, "hovering a tab focuses and shows it");
    gui.End();
}

void TestNavigation()
{
    Gui gui;
    gui.Begin(ui::Vec2(1280.0F, 720.0F));
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(ui::Vec2(1280.0F, 720.0F), 1.0F, {}));
    MenuFixture fx;
    ui::MenuState st;
    st.focus.fill(0);
    using Res = ui::Result;
    const std::array<NavStep, 23> script = {{
        {kD, 1, 0, 2, false, 50, 0, false, Res::None},
        {kOk, 1, 0, 2, false, 50, 0, true, Res::Changed},
        {kD, 1, 0, 3, false, 50, 0, true, Res::None},
        {kR, 1, 0, 3, false, 50, 0, true, Res::None},
        {kOk, 1, 0, 3, false, 50, 0, true, Res::None},
        {kR, 1, 0, 3, false, 60, 0, true, Res::Changed},
        {kL, 2, 0, 3, false, 40, 0, true, Res::Changed},
        {kBack, 1, 0, 3, false, 40, 0, true, Res::None},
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
        {kBack, 1, 0, 1, false, 40, 2, true, Res::Close},
        {kL, 1, 0, 1, true, 40, 2, true, Res::None},
    }};
    int n = 0;
    for (const NavStep& step : script)
    {
        RunNavStep(canvas, fx, st, step, n++);
    }
    gui.End();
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

void CheckMenuLayoutMatrix(ui::Vec2 win, const ui::UiFrame& frame, ui::Backend* backend,
                           const Keybindings& bindings, const std::string& size_tag)
{
    for (int tab = 0; tab < 4; ++tab)
    {
        for (int dialog = 0; dialog < 2; ++dialog)
        {
            backend->BeginFrame(win);
            ui::Probe probe;
            const ui::Canvas canvas(backend, frame, &probe);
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
            backend->EndFrame();
        }
    }
}

void CheckHudLayoutMatrix(ui::Vec2 win, const ui::UiFrame& frame, ui::Backend* backend,
                          const RuntimeMetrics& metrics, const std::vector<OsdToast>& toasts,
                          const Keybindings& bindings, const std::string& size_tag)
{
    for (int level = 1; level <= 2; ++level)
    {
        for (int corner = 0; corner < 4; ++corner)
        {
            backend->BeginFrame(win);
            ui::Probe probe;
            const ui::Canvas canvas(backend, frame, &probe);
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
            backend->EndFrame();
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
        const ui::Vec2 win(sz.w, sz.h);
        const float pw = sz.h * 4.0F / 3.0F;
        const ui::Rect game{std::max(0.0F, (sz.w - pw) * 0.5F), 0.0F,
                            std::min(sz.w, (sz.w + pw) * 0.5F), sz.h};
        const ui::UiFrame frame = ui::MakeFrame(win, sz.dpi, game);
        const std::string size_tag = std::to_string(static_cast<int>(sz.w)) + "x" +
                                     std::to_string(static_cast<int>(sz.h)) + "@" +
                                     std::to_string(sz.dpi);
        CheckMenuLayoutMatrix(win, frame, gui.backend.get(), bindings, size_tag);
        CheckHudLayoutMatrix(win, frame, gui.backend.get(), metrics, toasts, bindings, size_tag);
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
            const ui::Color32 neutral = ui::PadChip(fam.device, PadToken::LeftShoulder).color;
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
    OverlayState& ov = controller.State();
    std::string modes;
    for (const RadialFrame& f : tc.frames)
    {
        if (f.close)
        {
            overlay_detail::CloseAllMenus(ov);
        }
        RouterOutput router;
        router.radial_held = f.held;
        router.shell_triggers = f.trigger;
        router.shell_active = f.held ? Act(InputAction::Radial) : 0U;
        controller.AfterVBlank(router, false, FrameSample{});
        modes += ModeChar(ov.mode);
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

// F8 cycles the HUD through Off, which frees the tracker; the overlay must follow the live one.
void TestMetricsHudCycleFollowsLiveTracker()
{
    Settings settings;
    settings.metrics_hud_mode = 1;
    CHudFeature hud;
    hud.OnSettings(settings);
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.input = &input;
    config.metrics = [&hud]() -> MetricsTracker* { return hud.Metrics(); };
    config.on_settings_changed = [&hud, &settings]() { hud.OnSettings(settings); };
    controller.Install(config);
    RouterOutput press;
    press.shell_triggers = Act(InputAction::MetricsHud);
    const RouterOutput idle;
    for (int i = 0; i < 3; ++i)
    {
        controller.AfterVBlank(press, true, FrameSample{});
        controller.AfterVBlank(idle, true, FrameSample{});
    }
    CHECK_MSG(settings.metrics_hud_mode == 1, "F8 x3 returns to Simple");
    CHECK_MSG(hud.Metrics() != nullptr && hud.Metrics()->Count() > 0U,
              "re-enabled HUD tracker receives samples");
    controller.Close();
}

void Shot(const std::string& dir, const std::string& name, ui::Backend* backend, ui::Vec2 size)
{
    backend->EndFrame();
    ui_test::Raster raster(static_cast<int>(size.x), static_cast<int>(size.y));
    raster.Draw(backend->CaptureDrawData());
    CHECK_MSG(raster.Save(dir + "/" + name + ".png"), "save " + name);
}

void TakeSizeScreenshots(const std::string& dir, const Size& sz, OverlayState& ov,
                         ui::Backend* backend, const RuntimeMetrics& metrics,
                         const Keybindings& bindings)
{
    constexpr std::array<const char*, 4> kTabs = {"game", "display", "sound", "controls"};
    const ui::Vec2 win(sz.w, sz.h);
    const std::string tag =
        std::to_string(static_cast<int>(sz.w)) + "x" + std::to_string(static_cast<int>(sz.h));
    for (int t = 0; t < 4; ++t)
    {
        overlay_detail::OpenMenuOnTab(ov, static_cast<OverlayTab>(t));
        ov.menu_alpha = 1.0F;
        backend->BeginFrame(win);
        overlay_detail::DrawMainMenuShell(ov);
        Shot(dir, tag + "_menu_" + kTabs[static_cast<std::size_t>(t)], backend, win);
    }
    ov.menu.sub_view = ui::SubViewKind::SearchSettings;
    ov.menu.search_query = "output filter";
    backend->BeginFrame(win);
    overlay_detail::DrawMainMenuShell(ov);
    Shot(dir, tag + "_menu_search", backend, win);
    overlay_detail::CloseAllMenus(ov);
    overlay_detail::SetMode(ov, OverlayMode::Radial);
    backend->BeginFrame(win);
    overlay_detail::DrawRadialMode(ov);
    Shot(dir, tag + "_radial", backend, win);
    overlay_detail::CloseAllMenus(ov);
    const ui::UiFrame frame = ui::MakeFrame(win, 1.0F, {});
    std::vector<OsdToast> toasts = {{"Saved to slot 1", theme::kAccent, 2.0F, 3.0F}};
    for (int level = 1; level <= 2; ++level)
    {
        backend->BeginFrame(win);
        const ui::Canvas canvas(backend, frame);
        HudScene scene;
        scene.metrics = &metrics;
        scene.level = level;
        scene.corner = 1;
        scene.opacity = 60;
        scene.banner = level == 2;
        scene.toasts = toasts;
        scene.bindings = &bindings;
        DrawHudScene(canvas, scene);
        Shot(dir, tag + "_hud" + std::to_string(level), backend, win);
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
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    const Keybindings bindings = DefaultKeybindings();
    RuntimeMetrics metrics;
    metrics.summary.display_fps = 59.9F;
    metrics.summary.avg_ms = 16.7F;
    metrics.display_w = 320;
    metrics.display_h = 240;
    metrics.internal_res = 2;
    for (const Size& sz : kSizes)
    {
        TakeSizeScreenshots(dir, sz, ov, gui.backend.get(), metrics, bindings);
    }
    ov.active_backend = nullptr;
    controller.Close();
}

void PopulateTestSkinAssets(machine::BakedUiSkin& s)
{
    s.ps_buttons.fill({0.0F, 0.75F, 0.125F, 0.9375F, 8, 12});
    for (machine::SkinGlyph& g : s.font_ascii)
    {
        g = {{0.0F, 0.5F, 0.125F, 0.6875F, 8, 12}, 0, 6U, 5U};
    }
    s.font_symbols.fill({0.0F, 0.5F, 0.125F, 0.6875F, 8, 12});
    s.icons8.fill({0.0F, 0.0F, 0.125F, 0.125F, 8, 8});
    s.icons16.fill({0.0F, 0.0F, 0.25F, 0.25F, 16, 16});
    for (machine::SkinSfxClip& clip : s.sfx)
    {
        clip.sample_rate = machine::kSkinSfxSampleRate;
        clip.pcm.assign(64U, 1024);
    }
}

machine::BakedUiSkin MakeTestBakedSkin()
{
    machine::BakedUiSkin s;
    s.width = 64;
    s.height = 64;
    s.source_hash = 0x123456789ABCDEF0ULL;
    s.rgba.assign(static_cast<std::size_t>(s.width) * static_cast<std::size_t>(s.height) * 4U,
                  255U);
    s.panel_tile = {0.0F, 0.0F, 0.25F, 0.25F, 16, 16};
    s.panel_tiles.fill(s.panel_tile);
    s.frame = {0.0F,   0.0F,   0.625F, 0.625F, 0.25F, 0.25F,
               0.375F, 0.375F, 16.0F,  16.0F,  16.0F, 16.0F};
    const machine::SkinUvRect corner{0.0F, 0.0F, 0.25F, 0.25F, 16, 16};
    const machine::SkinUvRect edge{0.0F, 0.0F, 0.125F, 0.125F, 8, 8};
    s.window_frame = {corner, edge, corner, edge, edge, edge, corner, edge, corner};
    s.scrollbar_thumb = edge;
    s.cursor = {0.625F, 0.0F, 1.0F, 0.2F, 24, 12};
    s.cursor_alt = s.cursor;
    PopulateTestSkinAssets(s);
    return s;
}

class CDummyDisc final : public psx::IDiscSource
{
public:
    std::optional<psx::DiscFile> Find(std::string_view /*path*/) override { return std::nullopt; }

    bool ReadSector(std::uint32_t /*lba*/, std::uint8_t* /*raw*/) override { return false; }

    [[nodiscard]] std::string Describe() const override { return "dummy"; }
};

class CFakeSkinProvider final : public machine::IUiSkinProvider
{
public:
    mutable int bake_calls = 0;

    [[nodiscard]] std::optional<std::uint64_t> SourceHash(psx::IDiscSource& /*disc*/) const override
    {
        return 0x123456789ABCDEF0ULL;
    }

    [[nodiscard]] bool Bake(psx::IDiscSource& /*disc*/, machine::BakedUiSkin& out) const override
    {
        ++bake_calls;
        out = MakeTestBakedSkin();
        return true;
    }
};

void CheckSkinEvictionCycle(OverlayState& ov, ui::Backend* backend, CDummyDisc& disc,
                            CFakeSkinProvider& provider, const std::filesystem::path& cache_dir)
{
    CHECK(ov.skin_atlas.TotalBytes() == 0U && !ov.skin_atlas.Loaded() && provider.bake_calls == 0);
    CHECK(ov.skin_atlas.EnsureLoaded(backend, &disc, &provider, cache_dir));
    CHECK(ov.skin_atlas.Loaded() && ov.skin_atlas.AtlasBytes() > 0U &&
          ov.skin_atlas.SfxBytes() > 0U);
    CHECK(ov.skin_atlas.TotalBytes() == ov.skin_atlas.AtlasBytes() + ov.skin_atlas.SfxBytes());
    CHECK(provider.bake_calls == 1);

    ov.mode = OverlayMode::Hidden;
    overlay_detail::TickSkinIdleEviction(ov, 31.0F);
    CHECK(ov.skin_atlas.TotalBytes() == 0U && !ov.skin_atlas.Loaded());

    CHECK(ov.skin_atlas.EnsureLoaded(backend, &disc, &provider, cache_dir));
    CHECK(ov.skin_atlas.Loaded() && ov.skin_atlas.SfxBytes() > 0U && provider.bake_calls == 1);
}

void TestLazySkinAtlas()
{
    Gui native;
    Settings settings;
    CDummyDisc disc;
    CFakeSkinProvider provider;
    machine::Game game{};
    game.ui_skin = &provider;
    CFakeInput input;
    input.Install({});
    const std::filesystem::path tmp_dir =
        std::filesystem::temp_directory_path() / "bof3-ui2d-skin-cache-test";
    std::filesystem::remove_all(tmp_dir);

    OverlayController controller;
    OverlayConfig cfg;
    cfg.game = &game;
    cfg.disc = &disc;
    cfg.settings = &settings;
    cfg.input = &input;
    cfg.data_dir = tmp_dir;
    cfg.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = native.backend.get();
    CheckSkinEvictionCycle(ov, native.backend.get(), disc, provider, tmp_dir / "cache");
    ov.skin_atlas.Release(native.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
    std::filesystem::remove_all(tmp_dir);
}

int CountBasicFocusableRows(const ui::Tab& tab)
{
    int count = 0;
    for (const ui::Row& r : tab.rows)
    {
        if (r.Focusable())
        {
            ++count;
        }
    }
    return count;
}

void StepMenuPad(const ui::Canvas& canvas, OverlayState& ov, ui::NavMask keys)
{
    ui::Model model;
    overlay_detail::BuildMenuModel(ov, model);
    const ui::Result res =
        ui::Update(canvas, model, ov.menu, keys, ui::Mouse{}, overlay_detail::ActiveTheme(ov));
    if (res == ui::Result::Changed)
    {
        overlay_detail::ApplyMenuChanges(ov);
    }
    else if (res == ui::Result::Close)
    {
        overlay_detail::CloseAllMenus(ov);
    }
}

void CheckMenuPadChanges(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    constexpr ui::NavMask kTabNext = ui::Bit(ui::NavKey::TabNext);
    // machine::Game tab: Choice change (Fast-Forward Speed is row 2).
    const unsigned ff_before = settings.fast_forward_speed;
    StepMenuPad(canvas, ov, kD);
    StepMenuPad(canvas, ov, kD);
    StepMenuPad(canvas, ov, kR);
    CHECK(settings.fast_forward_speed != ff_before);
    CHECK(!ov.menu.in_tabs);

    // Open Save States sub-view (row 1), navigate 2x5 grid, cycle action, Back.
    StepMenuPad(canvas, ov, kU);
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.sub_view == ui::SubViewKind::SaveStates);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kD);
    CHECK(ov.menu.sub_focus == 6);
    StepMenuPad(canvas, ov, kTabNext);
    CHECK(ov.menu.save_action == 1);
    StepMenuPad(canvas, ov, kBack);
    CHECK(ov.menu.sub_view == ui::SubViewKind::None);

    // Sound tab (L1/R1 x2): Slider (Master Volume) + Toggle (Mute).
    StepMenuPad(canvas, ov, kTabNext);
    CHECK(ov.menu.tab == 1);
    StepMenuPad(canvas, ov, kTabNext);
    CHECK(ov.menu.tab == 2);
    const float vol_before = settings.volume;
    StepMenuPad(canvas, ov, kOk);
    StepMenuPad(canvas, ov, kL);
    CHECK(settings.volume < vol_before);
    StepMenuPad(canvas, ov, kD);
    StepMenuPad(canvas, ov, kD);
    StepMenuPad(canvas, ov, kD);
    StepMenuPad(canvas, ov, kOk);
    CHECK(settings.muted);
    StepMenuPad(canvas, ov, kTabNext);
    CHECK(ov.menu.tab == 3);
}

void CheckRadialAndVanillaPad(OverlayState& ov, Settings& settings)
{
    // 1-press Back closes menu and re-collapses Advanced.
    ov.menu.advanced_open[0] = true;
    overlay_detail::CloseAllMenus(ov);
    CHECK(ov.mode == OverlayMode::Hidden);
    CHECK(!ov.menu.advanced_open[0]);

    // Radial hold (5 VBlanks latch) + D-pad step + L1/R1 slot cycle + release toggles FF.
    RouterOutput r{};
    r.radial_held = true;
    for (int i = 0; i < 5; ++i)
    {
        overlay_detail::UpdateRadial(ov, r);
    }
    CHECK(ov.mode == OverlayMode::Radial);
    ov.nav_fired = ui::Bit(ui::NavKey::TabNext) | ui::Bit(ui::NavKey::Right);
    overlay_detail::DrawRadialMode(ov);
    CHECK(ov.active_slot == 2);
    CHECK(ov.radial.hovered == 0);
    ov.nav_fired = ui::Bit(ui::NavKey::Right);
    overlay_detail::DrawRadialMode(ov);
    overlay_detail::DrawRadialMode(ov);
    overlay_detail::DrawRadialMode(ov);
    CHECK(ov.radial.hovered == 3);
    r.radial_held = false;
    overlay_detail::UpdateRadial(ov, r);
    CHECK(ov.mode == OverlayMode::Hidden);
    CHECK(ov.fast_forward_active);

    // Radial SW wedge toggles Fast Story; vanilla mode hides non-vanilla rows.
    r.radial_held = true;
    for (int i = 0; i < 5; ++i)
    {
        overlay_detail::UpdateRadial(ov, r);
    }
    CHECK(ov.mode == OverlayMode::Radial);
    ov.radial.hovered = 4;
    r.radial_held = false;
    overlay_detail::UpdateRadial(ov, r);
    CHECK(settings.message_speed == kInstantMessageSpeed);

    // Vanilla mode hides non-vanilla rows.
    ov.cfg.vanilla = true;
    ui::Model vm;
    overlay_detail::BuildMenuModel(ov, vm);
    CHECK(vm.vanilla);
    CHECK(CountBasicFocusableRows(vm[0]) < 6);
    settings.developer_mode = true;
    overlay_detail::BuildMenuModel(ov, vm);
    CHECK(vm.tab_count == 5);
}

bool HasRowLabel(const ui::Tab& tab, std::string_view label)
{
    return std::ranges::any_of(tab.rows, [label](const ui::Row& r) { return r.label == label; });
}

int FindRowIndex(const ui::Tab& tab, std::string_view label)
{
    for (std::size_t i = 0; i < tab.rows.size(); ++i)
    {
        if (tab.rows[i].label == label)
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void FocusRowByPad(const ui::Canvas& canvas, OverlayState& ov, int tab_idx, std::string_view label)
{
    ui::Model model;
    overlay_detail::BuildMenuModel(ov, model);
    const int target = FindRowIndex(model[static_cast<std::size_t>(tab_idx)], label);
    CHECK_MSG(target >= 0, "missing row " + std::string(label));
    if (target < 0)
    {
        return;
    }
    ov.menu.tab = tab_idx;
    ov.menu.in_tabs = false;
    ov.menu.sub_view = ui::SubViewKind::None;
    int guard = 0;
    while (ov.menu.focus[static_cast<std::size_t>(tab_idx)] != target && guard < 40)
    {
        const ui::NavMask dir = ov.menu.focus[static_cast<std::size_t>(tab_idx)] < target ? kD : kU;
        StepMenuPad(canvas, ov, dir);
        ++guard;
    }
    CHECK_MSG(ov.menu.focus[static_cast<std::size_t>(tab_idx)] == target,
              "failed to focus row " + std::string(label));
}

void FocusSubRowByPad(const ui::Canvas& canvas, OverlayState& ov, std::string_view prefix)
{
    ui::Model model;
    overlay_detail::BuildMenuModel(ov, model);
    int target = -1;
    for (std::size_t i = 0; i < model.sub_rows.size(); ++i)
    {
        if (model.sub_rows[i].label.starts_with(prefix))
        {
            target = static_cast<int>(i);
            break;
        }
    }
    CHECK_MSG(target >= 0, "missing sub row " + std::string(prefix));
    if (target < 0)
    {
        return;
    }
    int guard = 0;
    while (ov.menu.sub_focus != target && guard < 40)
    {
        StepMenuPad(canvas, ov, ov.menu.sub_focus < target ? kD : kU);
        ++guard;
    }
    CHECK_MSG(ov.menu.sub_focus == target, "failed to focus sub row " + std::string(prefix));
}

std::vector<DynamicChoice> MockAudioDevices()
{
    return {
        {"", "Default"},
        {"Headphones", "Headphones"},
        {"Speakers", "Speakers"},
    };
}

std::vector<DynamicChoice> MockDefaultAudioDeviceOnly()
{
    return {{"", "Default"}};
}

void CheckDisplayAndAudioDevicePad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    ui::Model model;
    overlay_detail::BuildMenuModel(ov, model);
    CHECK(HasRowLabel(model[1], "Aspect Ratio"));
    CHECK(HasRowLabel(model[1], "Widescreen"));
    CHECK(HasRowLabel(model[1], "Screen Filters"));
    CHECK(HasRowLabel(model[1], "Textures & Rendering"));
    FocusRowByPad(canvas, ov, 1, "Screen Filters");
    StepMenuPad(canvas, ov, kOk);
    overlay_detail::BuildMenuModel(ov, model);
    const auto has_sub = [&model](std::string_view label)
    {
        return std::ranges::any_of(model.sub_rows,
                                   [label](const ui::Row& r) { return r.label == label; });
    };
    CHECK(has_sub("Output Filter"));
    CHECK(has_sub("Post AA"));
    CHECK(has_sub("Display Effect"));
    StepMenuPad(canvas, ov, kBack);
    FocusRowByPad(canvas, ov, 1, "Textures & Rendering");
    StepMenuPad(canvas, ov, kOk);
    overlay_detail::BuildMenuModel(ov, model);
    CHECK(has_sub("Texture Filter"));
    CHECK(has_sub("Texture Policy"));
    StepMenuPad(canvas, ov, kBack);

    RegisterDynamicChoices("audio.device", &MockDefaultAudioDeviceOnly);
    FocusRowByPad(canvas, ov, 2, "Output & Latency");
    StepMenuPad(canvas, ov, kOk);
    overlay_detail::BuildMenuModel(ov, model);
    CHECK(!has_sub("Output Device"));
    CHECK(has_sub("Low-Pass Filter"));
    RegisterDynamicChoices("audio.device", &MockAudioDevices);
    overlay_detail::BuildMenuModel(ov, model);
    CHECK(has_sub("Output Device"));
    FocusSubRowByPad(canvas, ov, "Output Device");
    StepMenuPad(canvas, ov, kR);
    CHECK(settings.audio_device == "Headphones");
    settings.audio_device = "Old USB DAC";
    overlay_detail::BuildMenuModel(ov, model);
    const auto dev = std::ranges::find_if(model.sub_rows, [](const ui::Row& r)
                                          { return r.label == "Output Device"; });
    CHECK(dev != model.sub_rows.end() && dev->options.size() == 4U);
    StepMenuPad(canvas, ov, kL);
    CHECK(settings.audio_device == "Speakers");
    StepMenuPad(canvas, ov, kBack);
}

void CheckMemoryCardsPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    const std::filesystem::path mc_dir =
        std::filesystem::temp_directory_path() / "bof3-ui-memcards-pad-test";
    std::filesystem::remove_all(mc_dir);
    std::filesystem::create_directories(mc_dir);
    ov.cfg.save_dir = mc_dir;
    ov.menu.advanced_open[0] = true;
    FocusRowByPad(canvas, ov, 0, "Memory Cards");
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.sub_view == ui::SubViewKind::MemoryCards);

    FocusSubRowByPad(canvas, ov, "Create New Card");
    StepMenuPad(canvas, ov, kOk);
    CHECK(std::filesystem::exists(mc_dir / "card3.mcr"));

    FocusSubRowByPad(canvas, ov, "Slot 1 Card");
    StepMenuPad(canvas, ov, kR);
    CHECK(settings.memcard_slot1 == "card2.mcr");

    FocusSubRowByPad(canvas, ov, "Copy Slot 1");
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.dialog);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(!ov.menu.dialog);
    CHECK(std::filesystem::exists(mc_dir / "card2_copy1.mcr"));

    FocusSubRowByPad(canvas, ov, "Delete card2_copy1.mcr");
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.dialog);
    StepMenuPad(canvas, ov, kR);
    StepMenuPad(canvas, ov, kOk);
    CHECK(!ov.menu.dialog);
    CHECK(!std::filesystem::exists(mc_dir / "card2_copy1.mcr"));

    StepMenuPad(canvas, ov, kBack);
    CHECK(ov.menu.sub_view == ui::SubViewKind::None);
    ov.menu.advanced_open[0] = false;
    ov.cfg.save_dir.clear();
    std::filesystem::remove_all(mc_dir);
}

void CheckRadialSlotsPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    ov.menu.advanced_open[3] = true;
    FocusRowByPad(canvas, ov, 3, "Radial Menu Slots");
    StepMenuPad(canvas, ov, kOk);
    CHECK(ov.menu.sub_view == ui::SubViewKind::RadialSlots);
    const std::string slot0_before = settings.radial_slots[0];
    while (settings.radial_slots[0] != "no_encounters")
    {
        const std::string prev = settings.radial_slots[0];
        StepMenuPad(canvas, ov, kR);
        if (settings.radial_slots[0] == prev)
        {
            break;
        }
    }
    CHECK(settings.radial_slots[0] == "no_encounters");
    StepMenuPad(canvas, ov, kBack);
    CHECK(ov.menu.sub_view == ui::SubViewKind::None);
    ov.menu.advanced_open[3] = false;
    StepMenuPad(canvas, ov, kBack);
    CHECK(ov.mode == OverlayMode::Hidden);

    RouterOutput r{};
    r.radial_held = true;
    for (int i = 0; i < 5; ++i)
    {
        overlay_detail::UpdateRadial(ov, r);
    }
    CHECK(ov.mode == OverlayMode::Radial);
    ov.radial.hovered = 0;
    r.radial_held = false;
    overlay_detail::UpdateRadial(ov, r);
    CHECK(settings.cheats.no_random_encounters);

    ui::ExecuteConsoleCommand(ov.console, "no_encounters", ov);
    CHECK(!settings.cheats.no_random_encounters);
    settings.radial_slots[0] = slot0_before;
}

void CheckCheatMultiplierCommands(OverlayState& ov, Settings& settings)
{
    for (const std::string_view name :
         {"cycle_exp_multiplier", "cycle_zenny_multiplier", "cycle_drop_rate_multiplier"})
    {
        const overlay_detail::OverlayCommandInfo* info = overlay_detail::FindOverlayCommand(name);
        CHECK(info != nullptr && info->radial_assignable && info->vanilla_disabled);
    }
    ui::ExecuteConsoleCommand(ov.console, "cycle_exp_multiplier", ov);
    ui::ExecuteConsoleCommand(ov.console, "cycle_zenny_multiplier", ov);
    ui::ExecuteConsoleCommand(ov.console, "cycle_drop_rate_multiplier", ov);
    CHECK(settings.cheats.exp_multiplier == 2 && settings.cheats.zenny_multiplier == 2 &&
          settings.cheats.drop_rate_multiplier == 2);
    settings.cheats.exp_multiplier = 1;
    settings.cheats.zenny_multiplier = 1;
    settings.cheats.drop_rate_multiplier = 1;
}

void CheckNewViewsPad(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    CheckDisplayAndAudioDevicePad(canvas, ov, settings);
    CheckMemoryCardsPad(canvas, ov, settings);
    CheckRadialSlotsPad(canvas, ov, settings);
    CheckCheatMultiplierCommands(ov, settings);
}

void CheckSearchInput(const Gui& gui, OverlayState& ov)
{
    const auto step = [&](ui::NavMask nav)
    {
        gui.Begin({1280.0F, 720.0F});
        ov.nav_fired = nav;
        overlay_detail::DrawMainMenuShell(ov);
        gui.End();
    };
    step(kOk);
    CHECK(ov.menu.sub_view == ui::SubViewKind::SearchSettings);
    step(kOk);
    CHECK(ov.menu.search_typing);

    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "Output filter";
    gui.backend->ProcessEvent(text);
    step(kD);
    CHECK(ov.menu.search_query == "Output filter");
    CHECK(ov.menu.search_typing && ov.menu.sub_focus == 0);

    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.key = SDLK_RETURN;
    gui.backend->ProcessEvent(key);
    step(kOk);
    CHECK(!ov.menu.search_typing);
    step(kD);
    CHECK(ov.menu.sub_focus == 1);
    ui::Model model;
    overlay_detail::BuildMenuModel(ov, model);
    CHECK(std::ranges::any_of(model.sub_rows,
                              [](const ui::Row& r) { return r.label == "Output Filter"; }));
    CHECK(!std::ranges::any_of(model.sub_rows,
                               [](const ui::Row& r) { return r.label == "Master Volume"; }));

    step(kU);
    step(kOk);
    CHECK(ov.menu.search_typing);
    key.key.key = SDLK_ESCAPE;
    gui.backend->ProcessEvent(key);
    step(kBack);
    CHECK(!ov.menu.search_typing && ov.menu.sub_view == ui::SubViewKind::SearchSettings);
    CHECK(ov.menu.search_query == "Output filter");
    step(kBack);
    CHECK(ov.menu.sub_view == ui::SubViewKind::None && ov.mode == OverlayMode::MainMenu);
}

void TestSearchInput()
{
    Gui gui;
    Settings settings;
    OverlayController controller;
    OverlayConfig cfg;
    cfg.settings = &settings;
    cfg.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = gui.backend.get();
    overlay_detail::OpenMenuOnTab(ov, OverlayTab::Game);
    ov.menu_alpha = 1.0F;

    const ui::Vec2 win(1280.0F, 720.0F);
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(win, 1.0F, {}));
    FocusRowByPad(canvas, ov, 0, "Search Settings");
    CheckSearchInput(gui, ov);
    ov.active_backend = nullptr;
    controller.Close();
}

void RunPadOnlySimulation()
{
    Gui native;
    Settings settings;
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig cfg;
    cfg.settings = &settings;
    cfg.input = &input;
    cfg.offscreen = true;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = native.backend.get();
    ov.last_input_gamepad = true;
    ov.pad_device = ui::Device::PlayStation;
    CHECK(ov.skin_atlas.LoadFromBaked(native.backend.get(), MakeTestBakedSkin()));

    const ui::Vec2 win(1280.0F, 720.0F);
    native.Begin(win);
    const ui::Canvas canvas(native.backend.get(), ui::MakeFrame(win, 1.0F, {}));
    overlay_detail::OpenMenuOnTab(ov, OverlayTab::Game);
    ov.menu_alpha = 1.0F;

    ui::Model model;
    overlay_detail::BuildMenuModel(ov, model);
    CHECK(overlay_detail::FindOverlayCommand("return_to_title") != nullptr);
    CHECK(HasRowLabel(model[1], "Aspect Ratio"));
    CHECK(HasRowLabel(model[0], "Gameplay"));
    CHECK(HasRowLabel(model[0], "Saving & Recovery"));
    CHECK(HasRowLabel(model[0], "Fast-Forward Speed"));
    CHECK(HasRowLabel(model[0], "Session & Reset"));
    overlay_detail::BuildMenuModel(ov, model);
    CHECK(model.tab_count == 4);
    for (int t = 0; t < model.tab_count; ++t)
    {
        CHECK_MSG(CountBasicFocusableRows(model[static_cast<std::size_t>(t)]) <= 13,
                  "tab " + std::to_string(t) + " basic row budget");
    }
    CheckMenuPadChanges(canvas, ov, settings);
    CheckNewViewsPad(canvas, ov, settings);
    CheckRadialAndVanillaPad(ov, settings);
    native.End();

    ov.skin_atlas.Release(native.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
}

void TestPadOnlySimulation()
{
    RunPadOnlySimulation();
}

void DrawRadialStep(const Gui& gui, OverlayState& ov, ui::NavMask nav)
{
    gui.Begin({640, 360});
    ov.nav_fired = nav;
    overlay_detail::DrawRadialMode(ov);
    gui.End();
}

void CheckRadialAdjustment(const Gui& gui, OverlayState& ov, const Settings& settings,
                           const int& changed)
{
    constexpr auto kNext = ui::Bit(ui::NavKey::TabNext);
    constexpr auto kPrev = ui::Bit(ui::NavKey::TabPrev);
    constexpr std::array<std::pair<ui::NavMask, int>, 8> kSteps{{
        {kNext, 2},
        {kNext, 4},
        {kNext, kInstantMessageSpeed},
        {kPrev, 4},
        {kNext, kInstantMessageSpeed},
        {kNext, 1},
        {kPrev, kInstantMessageSpeed},
        {kPrev, 4},
    }};
    const int initial_changes = changed;
    for (const auto& [nav, speed] : kSteps)
    {
        DrawRadialStep(gui, ov, nav);
        CHECK(settings.message_speed == speed);
    }
    CHECK(changed == initial_changes + 8);
    overlay_detail::UpdateRadial(ov, {});
    CHECK(ov.mode == OverlayMode::Hidden && settings.message_speed == 4 &&
          changed == initial_changes + 8);
}

void CheckRadialSettingBounds(const Gui& gui, OverlayState& ov, Settings& settings)
{
    constexpr auto kNext = ui::Bit(ui::NavKey::TabNext);
    constexpr auto kPrev = ui::Bit(ui::NavKey::TabPrev);
    settings.radial_slots[1] = "setting:audio.muted";
    ov.radial.hovered = 1;
    DrawRadialStep(gui, ov, kNext);
    CHECK(settings.muted);
    DrawRadialStep(gui, ov, kPrev);
    CHECK(!settings.muted);
    DrawRadialStep(gui, ov, kNext);
    CHECK(settings.muted);

    settings.radial_slots[2] = "setting:audio.volume";
    settings.volume = 1.0F;
    ov.radial.hovered = 2;
    DrawRadialStep(gui, ov, kNext);
    CHECK(std::fabs(settings.volume - 1.0F) < 0.01F);
    DrawRadialStep(gui, ov, kPrev);
    CHECK(std::fabs(settings.volume - 0.95F) < 0.01F);
    settings.volume = 0.02F;
    DrawRadialStep(gui, ov, kPrev);
    CHECK(std::fabs(settings.volume) < 0.01F);

    const SettingSpec* spec = FindSetting("gameplay.crash_backup_minutes");
    if (spec != nullptr && overlay_detail::IsRadialSetting(*spec))
    {
        settings.radial_slots[3] = "setting:gameplay.crash_backup_minutes";
        settings.crash_backup_minutes = spec->int_max;
        ov.radial.hovered = 3;
        DrawRadialStep(gui, ov, kNext);
        CHECK(settings.crash_backup_minutes == spec->int_max);
        DrawRadialStep(gui, ov, kPrev);
        CHECK(settings.crash_backup_minutes == spec->int_max - 1);
    }
    overlay_detail::UpdateRadial(ov, {});
    CHECK(ov.mode == OverlayMode::Hidden);
}

void CheckRadialBackCancels(const Gui& gui, OverlayState& ov)
{
    overlay_detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 5;
    DrawRadialStep(gui, ov, ui::Bit(ui::NavKey::Back));
    overlay_detail::UpdateRadial(ov, {});
    CHECK(ov.mode == OverlayMode::Hidden);
    ov.nav_fired = 0;
}

void TestRadialSettingsAndBounds()
{
    Gui gui;
    Settings settings;
    settings.radial_slots[0] = "setting:gameplay.message_speed";
    int changed = 0;
    const auto temp = test_util::MakeTempDir("bof3-radial-settings");
    CFakeInput input;
    input.Install({});
    OverlayConfig cfg;
    cfg.settings_file = temp / "bof3.toml";
    cfg.settings = &settings;
    cfg.input = &input;
    cfg.offscreen = true;
    cfg.on_settings_changed = [&] { ++changed; };
    OverlayController controller;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    const SettingSpec* slot_spec = FindSetting("radial.slot_1");
    CHECK(slot_spec != nullptr);
    if (slot_spec != nullptr)
    {
        const auto choices = ResolveDynamicChoices(*slot_spec);
        CHECK(std::ranges::any_of(choices, [](const DynamicChoice& c)
                                  { return c.config_name == "setting:gameplay.message_speed"; }));
        CHECK(std::ranges::any_of(choices,
                                  [](const DynamicChoice& c) { return c.config_name == "save"; }));
    }
    ov.active_backend = gui.backend.get();
    ov.last_input_gamepad = true;
    ov.pad_device = ui::Device::PlayStation;
    CHECK(ov.skin_atlas.LoadFromBaked(gui.backend.get(), MakeTestBakedSkin()));
    overlay_detail::SetMode(ov, OverlayMode::Radial);
    ov.radial.hovered = 0;
    CheckRadialAdjustment(gui, ov, settings, changed);
    overlay_detail::SetMode(ov, OverlayMode::Radial);
    CheckRadialSettingBounds(gui, ov, settings);
    CheckRadialBackCancels(gui, ov);
    ov.skin_atlas.Release(gui.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
    CHECK(ReadSettings(cfg.settings_file).message_speed == 4);
    std::filesystem::remove_all(temp);
}

void VerifyStructuralProbe(ui::Backend* backend, int w, int h, const ui::Probe& probe,
                           bool expect_focus, const std::string& tag)
{
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), tag + " empty draw data");
    CheckProbe(probe, ui::Rect{0.0F, 0.0F, static_cast<float>(w), static_cast<float>(h)}, tag,
               false);
    bool has_focus = false;
    bool has_text = false;
    for (const ui::ProbeItem& item : probe.items)
    {
        if (item.name == "focus" && !item.rect.Empty())
        {
            has_focus = true;
        }
        if (item.kind == ui::ProbeKind::Label || item.kind == ui::ProbeKind::Value)
        {
            has_text = true;
        }
    }
    CHECK_MSG(has_text, tag + " missing text");
    if (expect_focus)
    {
        CHECK_MSG(has_focus, tag + " missing focus rect");
    }
}

void CheckHudStructural(ui::Backend* backend, const RuntimeMetrics& metrics,
                        const Keybindings& bindings, const ui::UiFrame& frame, int w, int h,
                        int level, bool banner, const std::string& tag,
                        const theme::UiTheme& ui_theme)
{
    backend->BeginFrame({static_cast<float>(w), static_cast<float>(h)});
    ui::Probe probe;
    const ui::Canvas canvas(backend, frame, &probe);
    const std::vector<OsdToast> toasts = {{"Saved Slot 1", ui_theme.accent, 2.0F, 2.55F}};
    HudScene scene;
    scene.metrics = &metrics;
    scene.level = level;
    scene.banner = banner;
    scene.toasts = toasts;
    scene.bindings = &bindings;
    scene.ui_theme = &ui_theme;
    DrawHudScene(canvas, scene);
    backend->EndFrame();
    VerifyStructuralProbe(backend, w, h, probe, false, tag);
}

void CheckExtraStructuralSurfaces(ui::Backend* backend, OverlayState& ov,
                                  const RuntimeMetrics& metrics, const Keybindings& bindings,
                                  const ui::UiFrame& frame, int w, int h, const std::string& pfx,
                                  const theme::UiTheme& ui_theme)
{
    const ui::Vec2 win(static_cast<float>(w), static_cast<float>(h));
    const std::array<ui::SubViewKind, 4> subs = {
        ui::SubViewKind::SaveStates,
        ui::SubViewKind::Boosters,
        ui::SubViewKind::MemoryCards,
        ui::SubViewKind::RadialSlots,
    };
    const std::array<const char*, 4> sub_names = {"saves", "boosters", "memcards", "radial_slots"};
    for (std::size_t i = 0; i < subs.size(); ++i)
    {
        const ui::SubViewKind sub = subs[i];
        backend->BeginFrame(win);
        ui::Probe probe;
        const ui::Canvas c(backend, frame, &probe);
        ov.menu.tab = (sub == ui::SubViewKind::RadialSlots) ? 3 : 0;
        ov.menu.sub_view = sub;
        ui::Model model;
        overlay_detail::BuildMenuModel(ov, model);
        ui::Draw(c, model, ov.menu, ui::Device::PlayStation, bindings, 1.0F, "BOF III", ui_theme);
        backend->EndFrame();
        VerifyStructuralProbe(backend, w, h, probe, true, pfx + sub_names[i]);
    }
    ov.menu.sub_view = ui::SubViewKind::None;
    CheckHudStructural(backend, metrics, bindings, frame, w, h, 1, false, pfx + "hud_simple_toast",
                       ui_theme);

    backend->BeginFrame(win);
    ov.radial.hovered = 0;
    overlay_detail::DrawRadialMode(ov);
    backend->EndFrame();
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), pfx + "radial");

    backend->BeginFrame(win);
    ov.boot.editing_path = false;
    ov.boot.focused_btn = 2;
    overlay_detail::DrawBootCardFrame(ov, "Breath of Fire III", "USA (SLUS-00422)",
                                      "Drop disc image here.", false);
    backend->EndFrame();
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), pfx + "boot");

    backend->BeginFrame(win);
    ov.boot.editing_path = true;
    ov.boot.path_input = "/games/bof3/Breath of Fire III (USA).cue";
    overlay_detail::DrawBootCardFrame(ov, "Breath of Fire III", "USA (SLUS-00422)",
                                      "Drop disc image here.", false);
    backend->EndFrame();
    CHECK_MSG(!backend->CaptureDrawData().cmds.empty(), pfx + "boot_path_input");
    ov.boot.editing_path = false;
    ov.boot.path_input.clear();
}

void CheckStructuralCase(ui::Backend* backend, OverlayState& ov, const RuntimeMetrics& metrics,
                         const Keybindings& bindings, Size sz, bool game_theme)
{
    const ui::Vec2 win(sz.w, sz.h);
    const int w = static_cast<int>(sz.w);
    const int h = static_cast<int>(sz.h);
    const std::string pfx =
        std::to_string(w) + "x" + std::to_string(h) + (game_theme ? "_game_" : "_neutral_");
    const theme::UiTheme ui_theme =
        game_theme ? theme::MakeGameTheme(&ov.skin_atlas) : theme::MakeNeutralTheme();
    const ui::UiFrame frame = ui::MakeFrame(win, 1.0F, {});

    for (int tab = 0; tab < 5; ++tab)
    {
        backend->BeginFrame(win);
        ui::Probe probe;
        const ui::Canvas c(backend, frame, &probe);
        ov.menu.tab = tab;
        ov.menu.sub_view = ui::SubViewKind::None;
        ov.menu.advanced_open[static_cast<std::size_t>(tab)] = (tab == 0);
        ui::Model model;
        overlay_detail::BuildMenuModel(ov, model);
        ui::Draw(c, model, ov.menu, ui::Device::PlayStation, bindings, 1.0F, "BOF III", ui_theme);
        backend->EndFrame();
        VerifyStructuralProbe(backend, w, h, probe, true, pfx + "tab" + std::to_string(tab));
    }
    ov.menu.advanced_open.fill(false);

    backend->BeginFrame(win);
    ui::Probe cprobe;
    const ui::Canvas cc(backend, frame, &cprobe);
    ui::DrawConsole(cc, ov.console, ui::Device::PlayStation, bindings, ui_theme);
    backend->EndFrame();
    VerifyStructuralProbe(backend, w, h, cprobe, true, pfx + "console");

    CheckHudStructural(backend, metrics, bindings, frame, w, h, 2, true, pfx + "hud", ui_theme);
    CheckExtraStructuralSurfaces(backend, ov, metrics, bindings, frame, w, h, pfx, ui_theme);
}

void TestStructuralThemes()
{
    constexpr std::array<Size, 2> kSizes = {{
        {640.0F, 360.0F, 1.0F},
        {1280.0F, 720.0F, 1.0F},
    }};
    Gui native;
    Settings settings;
    settings.developer_mode = true;
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig cfg;
    cfg.settings = &settings;
    cfg.input = &input;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    ov.active_backend = native.backend.get();
    CHECK(ov.skin_atlas.LoadFromBaked(native.backend.get(), MakeTestBakedSkin()));
    const Keybindings bindings = DefaultKeybindings();
    RuntimeMetrics metrics;
    metrics.summary.display_fps = 60.0F;
    metrics.summary.avg_ms = 16.7F;
    metrics.display_w = 320;
    metrics.display_h = 240;

    for (const Size& sz : kSizes)
    {
        CheckStructuralCase(native.backend.get(), ov, metrics, bindings, sz, false);
        CheckStructuralCase(native.backend.get(), ov, metrics, bindings, sz, true);
    }
    ov.skin_atlas.Release(native.backend.get());
    ov.active_backend = nullptr;
    controller.Close();
}

void TestSaveThumbnailBackendLifetime()
{
    OverlayState ov;
    ov.menu.sub_view = ui::SubViewKind::SaveStates;
    ov.slots.front().summary = {
        .slot = 1, .occupied = true, .thumb_w = 1U, .thumb_h = 1U, .thumb_rgb = {12U, 34U, 56U}};
    ov.slot_dirty.front() = true;

    for (int cycle = 0; cycle < 2; ++cycle)
    {
        overlay_detail::RefreshDirtyThumbnails(ov);
        CHECK(ov.slot_dirty.front());

        Gui gui;
        ov.active_backend = gui.backend.get();
        overlay_detail::RefreshDirtyThumbnails(ov);
        CHECK(!ov.slot_dirty.front());
        ui::Model model;
        overlay_detail::BuildMenuModel(ov, model);
        const auto thumbnail = model.save_grid.front().thumbnail;
        CHECK(thumbnail != ui::kInvalidTexture);

        const ui::UiFrame frame;
        gui.Begin(frame.size);
        ui::Canvas(ov.active_backend, frame).Image(thumbnail, frame.Window());
        gui.End();
        const auto draw = gui.backend->CaptureDrawData();
        CHECK(draw.textures.size() == 2U);
        if (draw.textures.size() == 2U)
        {
            constexpr std::array<std::uint8_t, 4> kExpected = {12U, 34U, 56U, 255U};
            CHECK(std::ranges::equal(kExpected,
                                     std::span(draw.textures.back().pixels, kExpected.size())));
        }

        overlay_detail::ReleaseSlotTextures(ov);
        CHECK(ov.slots.front().texture == ui::kInvalidTexture);
        CHECK(gui.backend->CaptureDrawData().textures.size() == 1U);
        ov.active_backend = nullptr;
    }
}

void TestFrameTargetFollowsRegion()
{
    RuntimeMetrics metrics;
    CHECK(std::fabs(metrics.TargetFrameMs() - (1000.0F / 59.94F)) < 0.01F);
    metrics.is_pal = true;
    CHECK(std::fabs(metrics.TargetFrameMs() - 20.0F) < 0.01F);
    CHECK(metrics.VBlankHz() == 50.0F);
}

// Rewind seconds come straight from the buffer, so the rewind bar and radial badge are right even
// when the metrics HUD (which used to be the only thing refreshing them) is hidden.
void TestRewindSecondsReadLiveBuffer()
{
    Settings settings;
    settings.metrics_hud_mode = 0;
    std::unique_ptr<core::RewindBuffer> buffer;
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.rewind_buffer = [&buffer]() { return buffer.get(); };
    controller.Install(config);
    const OverlayState& ov = controller.State();
    CHECK(overlay_detail::ActiveRewind(ov) == nullptr);
    CHECK(overlay_detail::RewindFrameCount(ov) == 0U);
    CHECK(overlay_detail::RewindBufferedSeconds(ov) == 0.0F);
    buffer = std::make_unique<core::RewindBuffer>();
    CHECK(overlay_detail::ActiveRewind(ov) == buffer.get());
    const std::vector<std::uint8_t> snap(4096U, 0x5AU);
    for (std::uint64_t vsync : {600U, 780U, 960U})
    {
        CHECK(buffer->Push(vsync, snap));
    }
    CHECK(overlay_detail::RewindFrameCount(ov) == 3U);
    CHECK(std::fabs(overlay_detail::RewindBufferedSeconds(ov) - (360.0F / 59.94F)) < 0.01F);
    CHECK(overlay_detail::VBlankSpanSeconds(960U, 600U) == 0.0F);
    CHECK(std::fabs(overlay_detail::VBlankSpanSeconds(0U, 5994U) - 100.0F) < 0.01F);
    controller.Close();
    buffer.reset();
}

}
}

int main()
{
    engine::test::TestSaveThumbnailBackendLifetime();
    engine::test::TestFrameTargetFollowsRegion();
    engine::test::TestRewindSecondsReadLiveBuffer();
    engine::test::TestNavigation();
    engine::test::TestMouseHover();
    engine::test::TestLayoutMatrix();
    engine::test::TestHintsAndGlyphs();
    engine::test::TestRadialSequence();
    engine::test::TestMetricsHudCycleFollowsLiveTracker();
    engine::test::TestLazySkinAtlas();
    engine::test::TestSearchInput();
    engine::test::TestPadOnlySimulation();
    engine::test::TestRadialSettingsAndBounds();
    engine::test::TestStructuralThemes();
    if (const char* dir = std::getenv("BOF3_UI_SHOTS"))
    {
        engine::test::TakeScreenshots(dir);
    }
    return engine::test::s_failures == 0 ? 0 : 1;
}
