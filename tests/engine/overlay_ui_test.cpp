#include "psx/disc.h"

#include "engine/input.h"
#include "engine/keybindings.h"
#include "engine/metrics.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/console.h"
#include "engine/ui/internal.h"
#include "engine/ui/menu.h"
#include "engine/ui/prompts.h"
#include "engine/ui/skin_atlas.h"
#include "engine/ui/theme.h"
#include "engine/ui/views.h"
#include "machine/game.h"
#include "machine/ui_skin.h"
#include "ui_raster.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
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
    explicit Gui(ui::BackendKind kind = ui::BackendKind::ImGui) : backend(ui::CreateBackend(kind))
    {
        backend->InitHeadless();
    }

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

    std::unique_ptr<ui::IBackend> backend;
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

void TestNavigation()
{
    Gui gui;
    gui.Begin(ui::Vec2(1280.0F, 720.0F));
    const ui::Canvas canvas(gui.backend.get(), ui::MakeFrame(ui::Vec2(1280.0F, 720.0F), 1.0F, {}));
    MenuFixture fx;
    ui::MenuState st;
    st.focus.fill(0);
    using Res = ui::Result;
    const std::array<NavStep, 20> script = {{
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

void CheckMenuLayoutMatrix(ui::Vec2 win, const ui::UiFrame& frame, ui::IBackend* backend,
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

void CheckHudLayoutMatrix(ui::Vec2 win, const ui::UiFrame& frame, ui::IBackend* backend,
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

void TestLayoutMatrixForBackend(ui::BackendKind kind, const char* tag_prefix)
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
    Gui gui(kind);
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
        const std::string size_tag =
            std::string(tag_prefix) + " " + std::to_string(static_cast<int>(sz.w)) + "x" +
            std::to_string(static_cast<int>(sz.h)) + "@" + std::to_string(sz.dpi);
        CheckMenuLayoutMatrix(win, frame, gui.backend.get(), bindings, size_tag);
        CheckHudLayoutMatrix(win, frame, gui.backend.get(), metrics, toasts, bindings, size_tag);
    }
}

void TestLayoutMatrix()
{
    TestLayoutMatrixForBackend(ui::BackendKind::ImGui, "imgui");
    TestLayoutMatrixForBackend(ui::BackendKind::Native, "native");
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

void Shot(const std::string& dir, const std::string& name, ui::IBackend* backend, ui::Vec2 size)
{
    backend->EndFrame();
    ui_test::Raster raster(static_cast<int>(size.x), static_cast<int>(size.y));
    raster.Draw(backend->CaptureDrawData());
    CHECK_MSG(raster.Save(dir + "/" + name + ".png"), "save " + name);
}

void TakeSizeScreenshots(const std::string& dir, const Size& sz, OverlayState& ov,
                         ui::IBackend* backend, const RuntimeMetrics& metrics,
                         const Keybindings& bindings)
{
    constexpr std::array<const char*, 4> kTabs = {"game", "display", "sound", "controls"};
    const ui::Vec2 win(sz.w, sz.h);
    const std::string tag =
        std::to_string(static_cast<int>(sz.w)) + "x" + std::to_string(static_cast<int>(sz.h));
    for (int t = 0; t < 4; ++t)
    {
        overlay_detail::OpenMenuOnTab(static_cast<OverlayTab>(t));
        ov.menu_alpha = 1.0F;
        backend->BeginFrame(win);
        overlay_detail::DrawMainMenuShell();
        Shot(dir, tag + "_menu_" + kTabs[static_cast<std::size_t>(t)], backend, win);
    }
    overlay_detail::CloseAllMenus();
    overlay_detail::SetMode(OverlayMode::Radial);
    backend->BeginFrame(win);
    overlay_detail::DrawRadialMode();
    Shot(dir, tag + "_radial", backend, win);
    overlay_detail::CloseAllMenus();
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
    OverlayState& ov = overlay_detail::Ov();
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

struct ParityStats
{
    std::size_t total_pixels = 0U;
    std::size_t diff_pixels = 0U;
    std::size_t diff_gt_aa = 0U;
    int max_channel_diff = 0;
    double mean_abs_diff = 0.0;
};

ParityStats CompareRasters(const ui_test::Raster& a, const ui_test::Raster& b, int aa_tol)
{
    ParityStats st{};
    const auto pa = a.Pixels();
    const auto pb = b.Pixels();
    st.total_pixels = static_cast<std::size_t>(a.Width()) * static_cast<std::size_t>(a.Height());
    double sum_abs = 0.0;
    for (std::size_t i = 0U; i < st.total_pixels; ++i)
    {
        const std::size_t off = i * 4U;
        const int dr = std::abs(static_cast<int>(pa[off + 0U]) - static_cast<int>(pb[off + 0U]));
        const int dg = std::abs(static_cast<int>(pa[off + 1U]) - static_cast<int>(pb[off + 1U]));
        const int db = std::abs(static_cast<int>(pa[off + 2U]) - static_cast<int>(pb[off + 2U]));
        const int m = std::max({dr, dg, db});
        sum_abs += static_cast<double>(dr + dg + db) / 3.0;
        if (m > 0)
        {
            ++st.diff_pixels;
        }
        if (m > aa_tol)
        {
            ++st.diff_gt_aa;
        }
        st.max_channel_diff = std::max(st.max_channel_diff, m);
    }
    st.mean_abs_diff = st.total_pixels > 0U ? sum_abs / static_cast<double>(st.total_pixels) : 0.0;
    return st;
}

bool SaveSideBySideCrop(const std::string& path, const ui_test::Raster& a, const ui_test::Raster& b,
                        int cx, int cy, int cw, int ch)
{
    constexpr int kDivider = 4;
    const int x0 = std::clamp(cx, 0, a.Width());
    const int y0 = std::clamp(cy, 0, a.Height());
    const int w = std::min(cw, a.Width() - x0);
    const int h = std::min(ch, a.Height() - y0);
    if (w <= 0 || h <= 0)
    {
        return false;
    }
    const int out_w = (w * 2) + kDivider;
    std::vector<std::uint8_t> out(
        static_cast<std::size_t>(out_w) * static_cast<std::size_t>(h) * 4U, 255U);
    const auto pa = a.Pixels();
    const auto pb = b.Pixels();
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const std::size_t src =
                ((static_cast<std::size_t>(y0 + y) * static_cast<std::size_t>(a.Width())) +
                 static_cast<std::size_t>(x0 + x)) *
                4U;
            const std::size_t dst_l =
                ((static_cast<std::size_t>(y) * static_cast<std::size_t>(out_w)) +
                 static_cast<std::size_t>(x)) *
                4U;
            const std::size_t dst_r =
                ((static_cast<std::size_t>(y) * static_cast<std::size_t>(out_w)) +
                 static_cast<std::size_t>(w + kDivider + x)) *
                4U;
            for (std::size_t c = 0U; c < 4U; ++c)
            {
                out[dst_l + c] = pa[src + c];
                out[dst_r + c] = pb[src + c];
            }
        }
        for (int x = 0; x < kDivider; ++x)
        {
            const std::size_t div =
                ((static_cast<std::size_t>(y) * static_cast<std::size_t>(out_w)) +
                 static_cast<std::size_t>(w + x)) *
                4U;
            out[div + 0U] = 200U;
            out[div + 1U] = 188U;
            out[div + 2U] = 168U;
            out[div + 3U] = 255U;
        }
    }
    return ui_test::Raster::SaveRgba(path, out_w, h, out);
}

void DrawGeometryScene(const ui::Canvas& c)
{
    c.Fill(ui::Rect{20.0F, 20.0F, 180.0F, 100.0F}, ui::Color(theme::kCard));
    c.Border(ui::Rect{20.0F, 20.0F, 180.0F, 100.0F}, ui::Color(theme::kAccent), 2.5F);
    c.Fill(ui::Rect{200.0F, 20.0F, 360.0F, 100.0F}, ui::Color(theme::kCardActive), 10.0F);
    c.Border(ui::Rect{200.0F, 20.0F, 360.0F, 100.0F}, ui::Color(theme::kBorder), 1.0F, 10.0F);
    c.FillMultiColor(ui::Rect{380.0F, 20.0F, 540.0F, 100.0F}, ui::Color(theme::kAccent),
                     ui::Color(theme::kDanger), ui::Color(theme::kRail), ui::Color(theme::kCard));
    c.Line(ui::Vec2(20.0F, 130.0F), ui::Vec2(300.0F, 130.0F), ui::Color(theme::kAccent), 1.0F);
    c.Line(ui::Vec2(20.0F, 150.0F), ui::Vec2(300.0F, 180.0F), ui::Color(theme::kDanger), 2.5F);
    c.TriangleFilled(ui::Vec2(40.0F, 200.0F), ui::Vec2(120.0F, 220.0F), ui::Vec2(60.0F, 280.0F),
                     ui::Color(theme::kAccent));
    c.CircleFilled(ui::Vec2(220.0F, 240.0F), 42.0F, ui::Color(theme::kRail));
    const std::array<ui::Vec2, 6> concave = {{
        {320.0F, 190.0F},
        {420.0F, 190.0F},
        {420.0F, 290.0F},
        {370.0F, 240.0F},
        {320.0F, 290.0F},
        {340.0F, 230.0F},
    }};
    c.ConcavePolyFilled(concave, ui::Color(theme::kCardHover));
    const std::array<ui::Vec2, 4> poly = {{
        {460.0F, 290.0F},
        {510.0F, 270.0F},
        {560.0F, 310.0F},
        {610.0F, 275.0F},
    }};
    c.Polyline(poly, ui::Color(theme::kAccent), 2.5F, false);
    c.PushClipRect(ui::Rect{460.0F, 180.0F, 560.0F, 260.0F}, true);
    c.Fill(ui::Rect{440.0F, 160.0F, 600.0F, 300.0F}, ui::Color(theme::kDangerFill));
    c.PopClipRect();
}

void TestGeometryParity()
{
    const ui::Vec2 win(640.0F, 360.0F);
    const ui::UiFrame frame = ui::MakeFrame(win, 1.0F, {});
    Gui imgui(ui::BackendKind::ImGui);
    Gui native(ui::BackendKind::Native);

    imgui.Begin(win);
    DrawGeometryScene(ui::Canvas(imgui.backend.get(), frame));
    imgui.End();
    ui_test::Raster ra(640, 360, true);
    ra.Draw(imgui.backend->CaptureDrawData());

    native.Begin(win);
    DrawGeometryScene(ui::Canvas(native.backend.get(), frame));
    native.End();
    ui_test::Raster rb(640, 360, true);
    rb.Draw(native.backend->CaptureDrawData());

    const ParityStats st = CompareRasters(ra, rb, 1);
    if (const char* pdir = std::getenv("BOF3_UI_PARITY_DIR"))
    {
        (void)ra.Save(std::string(pdir) + "/geometry_imgui.png");
        (void)rb.Save(std::string(pdir) + "/geometry_native.png");
        std::printf("geometry 640x360: diff>0=%zu diff>1=%zu max_diff=%d mean=%.4f\n",
                    st.diff_pixels, st.diff_gt_aa, st.max_channel_diff, st.mean_abs_diff);
    }
    CHECK_MSG(st.diff_gt_aa == 0U, "geometry parity diff>1=" + std::to_string(st.diff_gt_aa) +
                                       " max_diff=" + std::to_string(st.max_channel_diff));
}

enum class ParityPage : std::uint8_t
{
    MenuGame,
    MenuDisplay,
    MenuSound,
    MenuControls,
    Radial,
    HudSimple,
    HudDetailed,
    BootCard,
    Toasts,
};

struct PageEntry
{
    ParityPage page;
    const char* name;
};

void DrawParityHudOrToast(ui::IBackend* backend, ui::Vec2 win, const RuntimeMetrics& metrics,
                          const Keybindings& bindings, ParityPage page)
{
    const ui::UiFrame frame = ui::MakeFrame(win, 1.0F, {});
    const std::vector<OsdToast> toasts = {
        {"Saved State — Slot 1", theme::kAccent, 2.0F, 3.0F},
        {"Fast-Forward 4x", theme::kAccent, 1.8F, 3.0F},
    };
    const ui::Canvas canvas(backend, frame);
    HudScene scene;
    scene.toasts = toasts;
    scene.bindings = &bindings;
    if (page != ParityPage::Toasts)
    {
        scene.metrics = &metrics;
        scene.level = page == ParityPage::HudSimple ? 1 : 2;
        scene.corner = 1;
        scene.opacity = 60;
        scene.banner = page == ParityPage::HudDetailed;
        scene.fast_forward = true;
        scene.ff_speed = 4U;
    }
    DrawHudScene(canvas, scene);
}

void RenderParityPage(ui::IBackend* backend, ui::Vec2 win, OverlayState& ov,
                      const RuntimeMetrics& metrics, const Keybindings& bindings, ParityPage page)
{
    ov.active_backend = backend;
    backend->BeginFrame(win);
    switch (page)
    {
    case ParityPage::MenuGame:
    case ParityPage::MenuDisplay:
    case ParityPage::MenuSound:
    case ParityPage::MenuControls:
        overlay_detail::OpenMenuOnTab(static_cast<OverlayTab>(static_cast<int>(page)));
        ov.menu_alpha = 1.0F;
        overlay_detail::DrawMainMenuShell();
        break;
    case ParityPage::Radial:
        overlay_detail::CloseAllMenus();
        overlay_detail::SetMode(OverlayMode::Radial);
        overlay_detail::DrawRadialMode();
        break;
    case ParityPage::BootCard:
        overlay_detail::CloseAllMenus();
        overlay_detail::DrawBootCardFrame(
            "Breath of Fire III", "USA (SLUS-00422)",
            "Drop your Breath of Fire III (USA, SLUS-00422) disc image or extracted folder onto "
            "this window.",
            false);
        break;
    case ParityPage::HudSimple:
    case ParityPage::HudDetailed:
    case ParityPage::Toasts:
        overlay_detail::CloseAllMenus();
        DrawParityHudOrToast(backend, win, metrics, bindings, page);
        break;
    }
    backend->EndFrame();
}

void SaveParityOutput(const char* out_dir, const std::string& stag, const PageEntry& pe, int w,
                      const ui_test::Raster& ra, const ui_test::Raster& rb, const ParityStats& st,
                      double diff_pct, double gt_pct)
{
    if (out_dir == nullptr)
    {
        return;
    }
    std::printf("| %s | %s | %zu (%.3f%%) | %zu (%.3f%%) | %d | %.4f |\n", stag.c_str(), pe.name,
                st.diff_pixels, diff_pct, st.diff_gt_aa, gt_pct, st.max_channel_diff,
                st.mean_abs_diff);
    const std::string base = std::string(out_dir) + "/" + stag + "_" + pe.name;
    CHECK_MSG(ra.Save(base + "_imgui.png"), "save " + base + "_imgui.png");
    CHECK_MSG(rb.Save(base + "_native.png"), "save " + base + "_native.png");
    if (w == 1280 && pe.page == ParityPage::MenuGame)
    {
        CHECK_MSG(SaveSideBySideCrop(std::string(out_dir) + "/crop_menu_game_1280x720.png", ra, rb,
                                     140, 20, 480, 320),
                  "save crop_menu_game");
    }
    else if (w == 1280 && pe.page == ParityPage::BootCard)
    {
        CHECK_MSG(SaveSideBySideCrop(std::string(out_dir) + "/crop_boot_card_1280x720.png", ra, rb,
                                     340, 200, 560, 280),
                  "save crop_boot_card");
    }
}

void CheckParityCase(ui::IBackend* imgui_b, ui::IBackend* native_b, Size sz, const PageEntry& pe,
                     OverlayState& ov, const RuntimeMetrics& metrics, const Keybindings& bindings,
                     const char* out_dir)
{
    constexpr int kAaTolerance = 12;
    constexpr double kMaxMeanAbsDiff = 0.15;
    constexpr double kMaxDiffPct = 0.50;
    const ui::Vec2 win(sz.w, sz.h);
    const int w = static_cast<int>(sz.w);
    const int h = static_cast<int>(sz.h);
    const std::string stag = std::to_string(w) + "x" + std::to_string(h);

    RenderParityPage(imgui_b, win, ov, metrics, bindings, pe.page);
    ui_test::Raster ra(w, h, true);
    ra.Draw(imgui_b->CaptureDrawData());

    RenderParityPage(native_b, win, ov, metrics, bindings, pe.page);
    ui_test::Raster rb(w, h, true);
    rb.Draw(native_b->CaptureDrawData());

    const ParityStats st = CompareRasters(ra, rb, kAaTolerance);
    const double diff_pct =
        100.0 * static_cast<double>(st.diff_pixels) / static_cast<double>(st.total_pixels);
    const double gt_pct =
        100.0 * static_cast<double>(st.diff_gt_aa) / static_cast<double>(st.total_pixels);
    SaveParityOutput(out_dir, stag, pe, w, ra, rb, st, diff_pct, gt_pct);
    CHECK_MSG(st.mean_abs_diff <= kMaxMeanAbsDiff && diff_pct <= kMaxDiffPct,
              stag + " " + pe.name + " mean=" + std::to_string(st.mean_abs_diff) + " diff_pct=" +
                  std::to_string(diff_pct) + " max_diff=" + std::to_string(st.max_channel_diff));
}

void TestBackendParity()
{
    constexpr std::array<Size, 3> kSizes = {{
        {640.0F, 360.0F, 1.0F},
        {1280.0F, 720.0F, 1.0F},
        {1920.0F, 1080.0F, 1.0F},
    }};
    constexpr std::array<PageEntry, 9> kPages = {{
        {ParityPage::MenuGame, "menu_game"},
        {ParityPage::MenuDisplay, "menu_display"},
        {ParityPage::MenuSound, "menu_sound"},
        {ParityPage::MenuControls, "menu_controls"},
        {ParityPage::Radial, "radial"},
        {ParityPage::HudSimple, "hud_simple"},
        {ParityPage::HudDetailed, "hud_detailed"},
        {ParityPage::BootCard, "boot_card"},
        {ParityPage::Toasts, "toasts"},
    }};
    const char* out_dir = std::getenv("BOF3_UI_PARITY_DIR");
    Gui imgui(ui::BackendKind::ImGui);
    Gui native(ui::BackendKind::Native);
    Settings settings;
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig config;
    config.settings = &settings;
    config.input = &input;
    controller.Install(config);
    OverlayState& ov = overlay_detail::Ov();
    const Keybindings bindings = DefaultKeybindings();
    RuntimeMetrics metrics;
    metrics.summary.display_fps = 59.9F;
    metrics.summary.avg_ms = 16.7F;
    metrics.display_w = 320;
    metrics.display_h = 240;
    metrics.internal_res = 2;

    for (const Size& sz : kSizes)
    {
        for (const PageEntry& pe : kPages)
        {
            CheckParityCase(imgui.backend.get(), native.backend.get(), sz, pe, ov, metrics,
                            bindings, out_dir);
        }
    }
    ov.active_backend = nullptr;
    controller.Close();
}

BakedUiSkin MakeTestBakedSkin()
{
    BakedUiSkin s;
    s.width = 64;
    s.height = 64;
    s.source_hash = 0x123456789ABCDEF0ULL;
    s.rgba.assign(static_cast<std::size_t>(s.width) * static_cast<std::size_t>(s.height) * 4U,
                  255U);
    s.panel_tile = {0.0F, 0.0F, 0.25F, 0.25F, 16, 16};
    s.frame = {0.0F,   0.0F,   0.625F, 0.625F, 0.25F, 0.25F,
               0.375F, 0.375F, 16.0F,  16.0F,  16.0F, 16.0F};
    s.cursor = {0.625F, 0.0F, 1.0F, 0.2F, 24, 12};
    for (SkinUvRect& b : s.ps_buttons)
    {
        b = {0.0F, 0.75F, 0.125F, 0.9375F, 8, 12};
    }
    return s;
}

class CDummyDisc final : public psx::IDiscSource
{
public:
    std::optional<psx::DiscFile> Find(std::string_view /*path*/) override { return std::nullopt; }

    bool ReadSector(std::uint32_t /*lba*/, std::uint8_t* /*raw*/) override { return false; }

    [[nodiscard]] std::string Describe() const override { return "dummy"; }
};

class CFakeSkinProvider final : public IUiSkinProvider
{
public:
    mutable int bake_calls = 0;

    [[nodiscard]] std::optional<std::uint64_t> SourceHash(psx::IDiscSource& /*disc*/) const override
    {
        return 0x123456789ABCDEF0ULL;
    }

    [[nodiscard]] bool Bake(psx::IDiscSource& /*disc*/, BakedUiSkin& out) const override
    {
        ++bake_calls;
        out = MakeTestBakedSkin();
        return true;
    }
};

void TestLazySkinAtlas()
{
    Gui native(ui::BackendKind::Native);
    Settings settings;
    settings.ui_theme = 0;
    CDummyDisc disc;
    CFakeSkinProvider provider;
    Game game{};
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
    controller.Install(cfg);
    OverlayState& ov = overlay_detail::Ov();
    ov.active_backend = native.backend.get();

    // Closed overlay must hold zero atlas bytes until first open.
    CHECK(ov.skin_atlas.AtlasBytes() == 0U);
    CHECK(!ov.skin_atlas.Loaded());
    CHECK(provider.bake_calls == 0);

    // First open loads lazily and caches to disk.
    const std::filesystem::path cache_dir = tmp_dir / "cache";
    CHECK(ov.skin_atlas.EnsureLoaded(native.backend.get(), &disc, &provider, cache_dir));
    CHECK(ov.skin_atlas.Loaded());
    CHECK(ov.skin_atlas.AtlasBytes() > 0U);
    CHECK(provider.bake_calls == 1);

    // Releasing frees atlas bytes back to zero; second load hits disk cache without re-baking.
    ov.skin_atlas.Release(native.backend.get());
    CHECK(ov.skin_atlas.AtlasBytes() == 0U);
    CHECK(!ov.skin_atlas.Loaded());
    CHECK(ov.skin_atlas.EnsureLoaded(native.backend.get(), &disc, &provider, cache_dir));
    CHECK(ov.skin_atlas.Loaded());
    CHECK(provider.bake_calls == 1);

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
    const ui::Result res = ui::Update(canvas, model, ov.menu, keys, ui::Mouse{});
    if (res == ui::Result::Changed)
    {
        overlay_detail::ApplyMenuChanges(ov);
    }
    else if (res == ui::Result::Close)
    {
        overlay_detail::CloseAllMenus();
    }
}

void CheckMenuPadChanges(const ui::Canvas& canvas, OverlayState& ov, Settings& settings)
{
    constexpr ui::NavMask kTabNext = ui::Bit(ui::NavKey::TabNext);
    // Game tab: Choice change (Fast-Forward Speed is row 2).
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
    overlay_detail::CloseAllMenus();
    CHECK(ov.mode == OverlayMode::Hidden);
    CHECK(!ov.menu.advanced_open[0]);

    // Radial hold (5 VBlanks latch) + D-pad step + L1/R1 slot cycle + release toggles FF.
    RouterOutput r{};
    r.radial_held = true;
    for (int i = 0; i < 5; ++i)
    {
        overlay_detail::UpdateRadial(r);
    }
    CHECK(ov.mode == OverlayMode::Radial);
    ov.nav_fired = ui::Bit(ui::NavKey::TabNext) | ui::Bit(ui::NavKey::Right);
    overlay_detail::DrawRadialMode();
    CHECK(ov.active_slot == 2);
    CHECK(ov.radial.hovered == 0);
    ov.nav_fired = ui::Bit(ui::NavKey::Right);
    overlay_detail::DrawRadialMode();
    overlay_detail::DrawRadialMode();
    overlay_detail::DrawRadialMode();
    CHECK(ov.radial.hovered == 3);
    r.radial_held = false;
    overlay_detail::UpdateRadial(r);
    CHECK(ov.mode == OverlayMode::Hidden);
    CHECK(ov.fast_forward_active);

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

void TestPadOnlySimulation()
{
    Gui native(ui::BackendKind::Native);
    Settings settings;
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig cfg;
    cfg.settings = &settings;
    cfg.input = &input;
    controller.Install(cfg);
    OverlayState& ov = overlay_detail::Ov();
    ov.active_backend = native.backend.get();
    ov.last_input_gamepad = true;
    ov.pad_device = ui::Device::PlayStation;

    const ui::Vec2 win(1280.0F, 720.0F);
    native.Begin(win);
    const ui::Canvas canvas(native.backend.get(), ui::MakeFrame(win, 1.0F, {}));
    overlay_detail::OpenMenuOnTab(OverlayTab::Game);
    ov.menu_alpha = 1.0F;

    ui::Model model;
    overlay_detail::BuildMenuModel(ov, model);
    CHECK(model.tab_count == 4);
    for (int t = 0; t < model.tab_count; ++t)
    {
        CHECK_MSG(CountBasicFocusableRows(model[static_cast<std::size_t>(t)]) <= 7,
                  "tab " + std::to_string(t) + " basic row budget");
    }
    CheckMenuPadChanges(canvas, ov, settings);
    StepMenuPad(canvas, ov, kBack);
    CHECK(ov.mode == OverlayMode::Hidden);
    CheckRadialAndVanillaPad(ov, settings);
    native.End();

    ov.active_backend = nullptr;
    controller.Close();
}

void VerifyStructuralRaster(ui::IBackend* backend, int w, int h, const ui::Probe& probe,
                            bool expect_focus, const std::string& tag)
{
    ui_test::Raster ras(w, h, true);
    ras.Draw(backend->CaptureDrawData());
    const auto pixels = ras.Pixels();
    int non_black = 0;
    for (std::size_t i = 0U; i < pixels.size(); i += 4U)
    {
        if (pixels[i] != 0U || pixels[i + 1U] != 0U || pixels[i + 2U] != 0U)
        {
            ++non_black;
        }
    }
    CHECK_MSG(non_black > 0, tag + " empty raster");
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

void CheckHudStructural(ui::IBackend* backend, const RuntimeMetrics& metrics,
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
    VerifyStructuralRaster(backend, w, h, probe, false, tag);
}

void CheckExtraStructuralSurfaces(ui::IBackend* backend, OverlayState& ov,
                                  const RuntimeMetrics& metrics, const Keybindings& bindings,
                                  const ui::UiFrame& frame, int w, int h, const std::string& pfx,
                                  const theme::UiTheme& ui_theme)
{
    const ui::Vec2 win(static_cast<float>(w), static_cast<float>(h));
    const std::array<ui::SubViewKind, 2> subs = {ui::SubViewKind::SaveStates,
                                                 ui::SubViewKind::Boosters};
    for (const ui::SubViewKind sub : subs)
    {
        backend->BeginFrame(win);
        ui::Probe probe;
        const ui::Canvas c(backend, frame, &probe);
        ov.menu.tab = 0;
        ov.menu.sub_view = sub;
        ui::Model model;
        overlay_detail::BuildMenuModel(ov, model);
        ui::Draw(c, model, ov.menu, ui::Device::PlayStation, bindings, 1.0F, "BOF III", ui_theme);
        backend->EndFrame();
        VerifyStructuralRaster(backend, w, h, probe, true,
                               pfx + (sub == ui::SubViewKind::SaveStates ? "saves" : "boosters"));
    }
    ov.menu.sub_view = ui::SubViewKind::None;
    CheckHudStructural(backend, metrics, bindings, frame, w, h, 1, false, pfx + "hud_simple_toast",
                       ui_theme);

    backend->BeginFrame(win);
    ov.radial.hovered = 0;
    overlay_detail::DrawRadialMode();
    backend->EndFrame();
    ui_test::Raster rad_ras(w, h, true);
    rad_ras.Draw(backend->CaptureDrawData());
    CHECK_MSG(!rad_ras.Pixels().empty(), pfx + "radial");

    backend->BeginFrame(win);
    overlay_detail::DrawBootCardFrame("Breath of Fire III", "USA (SLUS-00422)",
                                      "Drop disc image here.", false);
    backend->EndFrame();
    ui_test::Raster boot_ras(w, h, true);
    boot_ras.Draw(backend->CaptureDrawData());
    CHECK_MSG(!boot_ras.Pixels().empty(), pfx + "boot");
}

void CheckStructuralCase(ui::IBackend* backend, OverlayState& ov, const RuntimeMetrics& metrics,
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
        VerifyStructuralRaster(backend, w, h, probe, true, pfx + "tab" + std::to_string(tab));
    }
    ov.menu.advanced_open.fill(false);

    backend->BeginFrame(win);
    ui::Probe cprobe;
    const ui::Canvas cc(backend, frame, &cprobe);
    ui::DrawConsole(cc, ov.console, ui::Device::PlayStation, bindings, ui_theme);
    backend->EndFrame();
    VerifyStructuralRaster(backend, w, h, cprobe, true, pfx + "console");

    CheckHudStructural(backend, metrics, bindings, frame, w, h, 2, true, pfx + "hud", ui_theme);
    CheckExtraStructuralSurfaces(backend, ov, metrics, bindings, frame, w, h, pfx, ui_theme);
}

void TestStructuralThemes()
{
    constexpr std::array<Size, 3> kSizes = {{
        {640.0F, 360.0F, 1.0F},
        {1280.0F, 720.0F, 1.0F},
        {1920.0F, 1080.0F, 1.0F},
    }};
    Gui native(ui::BackendKind::Native);
    Settings settings;
    settings.developer_mode = true;
    CFakeInput input;
    input.Install({});
    OverlayController controller;
    OverlayConfig cfg;
    cfg.settings = &settings;
    cfg.input = &input;
    controller.Install(cfg);
    OverlayState& ov = overlay_detail::Ov();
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

}
}

int main()
{
    engine::test::TestNavigation();
    engine::test::TestLayoutMatrix();
    engine::test::TestHintsAndGlyphs();
    engine::test::TestRadialSequence();
    engine::test::TestGeometryParity();
    engine::test::TestBackendParity();
    engine::test::TestLazySkinAtlas();
    engine::test::TestPadOnlySimulation();
    engine::test::TestStructuralThemes();
    if (const char* dir = std::getenv("BOF3_UI_SHOTS"))
    {
        engine::test::TakeScreenshots(dir);
    }
    return engine::test::s_failures == 0 ? 0 : 1;
}
