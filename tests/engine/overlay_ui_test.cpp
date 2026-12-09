#include "engine/input_state.h"
#include "engine/keybindings.h"
#include "engine/overlay.h"
#include "engine/overlay_internal.h"
#include "engine/overlay_views.h"
#include "engine/ui/canvas.h"
#include "engine/ui/menu.h"
#include "engine/ui/prompts.h"
#include "ui_raster.h"
#include <imgui.h>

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

    void Begin(ImVec2 size)
    {
        ImGui::GetIO().DisplaySize = size;
        ui_test::UploadTextures();
        ImGui::NewFrame();
    }

    static void End()
    {
        ImGui::Render();
    }

    UiFonts fonts;
};

constexpr ui::NavMask U = 1U << static_cast<unsigned>(ui::NavKey::Up);
constexpr ui::NavMask D = 1U << static_cast<unsigned>(ui::NavKey::Down);
constexpr ui::NavMask L = 1U << static_cast<unsigned>(ui::NavKey::Left);
constexpr ui::NavMask R = 1U << static_cast<unsigned>(ui::NavKey::Right);
constexpr ui::NavMask OK = 1U << static_cast<unsigned>(ui::NavKey::Confirm);
constexpr ui::NavMask BACK = 1U << static_cast<unsigned>(ui::NavKey::Back);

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
        model[0].rows.push_back(ui::Slider("Level", 0, 100, 10, "%", [this] { return slider; },
                                           [this](int v) { slider = v; }));
        model[0].rows.push_back(ui::Header("Advanced"));
        model[0].rows.push_back(
            ui::Choice("Mode", {"A", "B", "C"}, [this] { return choice; }, [this](int v) { choice = v; }));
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

void TestNavigation()
{
    Gui gui;
    gui.Begin(ImVec2(1280.0F, 720.0F));
    const ui::Canvas canvas(ImGui::GetForegroundDrawList(), ui::MakeFrame(ImVec2(1280.0F, 720.0F), 1.0F, {}), gui.fonts);
    MenuFixture fx;
    ui::MenuState st;
    st.focus.fill(0);
    using Res = ui::Result;
    const std::array<NavStep, 21> script = {{
        {D, 1, 0, 2, false, 50, 0, false, Res::None},
        {OK, 1, 0, 2, false, 50, 0, true, Res::Changed},
        {D, 1, 0, 3, false, 50, 0, true, Res::None},
        {R, 1, 0, 3, false, 60, 0, true, Res::Changed},
        {L, 2, 0, 3, false, 40, 0, true, Res::Changed},
        {D, 1, 0, 5, false, 40, 0, true, Res::None},
        {R, 1, 0, 5, false, 40, 1, true, Res::Changed},
        {R, 2, 0, 5, false, 40, 2, true, Res::None},
        {D, 1, 0, 6, false, 40, 2, true, Res::None},
        {R, 1, 0, 6, false, 40, 2, true, Res::None},
        {L, 1, 0, 6, true, 40, 2, true, Res::None},
        {D, 1, 1, 0, true, 40, 2, true, Res::None},
        {R, 1, 1, 0, false, 40, 2, true, Res::None},
        {D, 1, 1, 1, false, 40, 2, true, Res::None},
        {L, 1, 1, 1, true, 40, 2, true, Res::None},
        {U, 1, 0, 0, true, 40, 2, true, Res::None},
        {R, 1, 0, 6, false, 40, 2, true, Res::None},
        {U, 7, 0, 1, false, 40, 2, true, Res::None},
        {BACK, 1, 0, 1, true, 40, 2, true, Res::None},
        {BACK, 1, 0, 1, true, 40, 2, true, Res::Close},
        {D, 1, 1, 1, true, 40, 2, true, Res::None},
    }};
    int n = 0;
    for (const NavStep& step : script)
    {
        Res res = Res::None;
        for (int i = 0; i < step.times; ++i)
        {
            res = ui::Update(canvas, fx.model, st, step.keys, ui::Mouse{});
            if (res == Res::Close)
            {
                break;
            }
        }
        const std::string tag = "step " + std::to_string(n++);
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
    Gui::End();
}

}
}

int main()
{
    engine::test::TestNavigation();
    return engine::test::s_failures == 0 ? 0 : 1;
}
