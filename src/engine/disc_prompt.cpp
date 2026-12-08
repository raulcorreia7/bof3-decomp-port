#include "engine/disc_prompt.h"

#include "core/log.h"
#include "engine/game.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay_views.h"
#include "engine/ui_fonts.h"
#include "engine/ui_theme.h"
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{
constexpr std::string_view kPortableMarker = "portable.txt";
constexpr std::string_view kSerialShape = "AAAA_000.00";
constexpr std::size_t kSerialLetters = 4;
constexpr std::size_t kSerialMidDigits = 3;
constexpr std::size_t kSerialTailOffset = 9;
constexpr std::size_t kSerialTailDigits = 2;
constexpr std::uint32_t kPollIntervalMs = 16;
constexpr int kFallbackWidth = 800;
constexpr int kFallbackHeight = 320;
constexpr int kLauncherWidth = 960;
constexpr int kLauncherHeight = 660;
constexpr int kFatalWidth = 680;
constexpr int kFatalHeight = 360;
constexpr float kTextScale = 2.0F;
constexpr float kMargin = 12.0F;
constexpr float kLineHeight = 12.0F;
constexpr std::size_t kLineChars = 46;
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr int kWindowStyleVars = 3;
constexpr float kCardMaxW = 680.0F;
constexpr float kCardPad = 24.0F;
constexpr float kCardRounding = 14.0F;
constexpr float kDropBoxPad = 24.0F;
constexpr float kDropRounding = 12.0F;
constexpr float kBtnWidth = 220.0F;
constexpr float kBtnHeight = 42.0F;
constexpr float kBtnGap = 14.0F;
constexpr float kSmallGap = 8.0F;
constexpr float kMedGap = 16.0F;
constexpr float kSettingsRailW = 200.0F;
constexpr float kNavBtnH = 38.0F;
constexpr float kAxisMax = 32767.0F;
constexpr float kErrorTintAlpha = 0.18F;
constexpr float kAccentBarH = 4.0F;

constexpr SDL_Color kBgColor{14, 20, 32, SDL_ALPHA_OPAQUE};
constexpr SDL_Color kTextColor{238, 242, 247, SDL_ALPHA_OPAQUE};
constexpr SDL_Color kHintColor{217, 167, 74, SDL_ALPHA_OPAQUE};

bool MatchesShape(char shape, char c)
{
    const auto byte = static_cast<unsigned char>(c);
    if (shape == 'A')
    {
        return std::isupper(byte) != 0;
    }
    if (shape == '0')
    {
        return std::isdigit(byte) != 0;
    }
    return c == shape;
}

bool FitsSerial(std::string_view text, std::size_t at)
{
    if (at + kSerialShape.size() > text.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < kSerialShape.size(); ++i)
    {
        if (!MatchesShape(kSerialShape[i], text[at + i]))
        {
            return false;
        }
    }
    return true;
}

struct Pick
{
    std::mutex mutex;
    std::optional<std::filesystem::path> chosen;
    std::atomic<bool> open{false};
};

void SDLCALL OnPicked(void* userdata, const char* const* filelist, [[maybe_unused]] int filter)
{
    auto* pick = static_cast<Pick*>(userdata);
    if (filelist != nullptr && filelist[0] != nullptr && filelist[0][0] != '\0')
    {
        const std::scoped_lock lock(pick->mutex);
        pick->chosen = std::filesystem::path(filelist[0]);
    }
    pick->open.store(false);
}

bool WindowlessDriver()
{
    const char* driver = std::getenv("SDL_VIDEO_DRIVER");
    return driver != nullptr &&
           (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
}

struct GpuDialogContext
{
    SDL_Window* window = nullptr;
    SDL_GPUDevice* device = nullptr;
    std::vector<SDL_Gamepad*> gamepads;
    UiFonts fonts{};
    bool ok = false;
};

void OpenLauncherGamepads(GpuDialogContext& ctx)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (!SDL_WasInit(SDL_INIT_GAMEPAD) && !SDL_InitSubSystem(SDL_INIT_GAMEPAD))
    {
        return;
    }
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count))
    {
        for (int i = 0; i < count; ++i)
        {
            if (SDL_Gamepad* pad = SDL_OpenGamepad(ids[i]))
            {
                ctx.gamepads.push_back(pad);
            }
        }
        SDL_free(ids);
    }
}

void CloseGpuDialog(GpuDialogContext& ctx)
{
    for (SDL_Gamepad* pad : ctx.gamepads)
    {
        SDL_CloseGamepad(pad);
    }
    ctx.gamepads.clear();
    if (ctx.ok)
    {
        SDL_WaitForGPUIdle(ctx.device);
        ImGui_ImplSDLGPU3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        ctx.ok = false;
    }
    if (ctx.device != nullptr && ctx.window != nullptr)
    {
        SDL_ReleaseWindowFromGPUDevice(ctx.device, ctx.window);
    }
    if (ctx.device != nullptr)
    {
        SDL_DestroyGPUDevice(ctx.device);
        ctx.device = nullptr;
    }
    if (ctx.window != nullptr)
    {
        SDL_DestroyWindow(ctx.window);
        ctx.window = nullptr;
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

bool InitGpuDialog(GpuDialogContext& ctx, std::string_view title, int width, int height,
                   bool resizable)
{
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    {
        return false;
    }
    const SDL_GPUShaderFormat formats =
#if defined(_WIN32)
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXBC;
#elif defined(__APPLE__)
        SDL_GPU_SHADERFORMAT_MSL;
#else
        SDL_GPU_SHADERFORMAT_SPIRV;
#endif
    ctx.device = SDL_CreateGPUDevice(formats, false, nullptr);
    if (ctx.device == nullptr)
    {
        CloseGpuDialog(ctx);
        return false;
    }
    const SDL_WindowFlags flags =
        SDL_WINDOW_HIGH_PIXEL_DENSITY | (resizable ? SDL_WINDOW_RESIZABLE : SDL_WindowFlags{0});
    ctx.window = SDL_CreateWindow(std::string(title).c_str(), width, height, flags);
    if (ctx.window == nullptr || !SDL_ClaimWindowForGPUDevice(ctx.device, ctx.window))
    {
        CloseGpuDialog(ctx);
        return false;
    }
    OpenLauncherGamepads(ctx);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    ctx.fonts = LoadUiFonts(io);
    const float scale = SDL_GetWindowDisplayScale(ctx.window);
    ApplyRpgTheme(scale > 0.0F ? scale : 1.0F);
    ImGui_ImplSDL3_InitForSDLGPU(ctx.window);
    ImGui_ImplSDLGPU3_InitInfo info{};
    info.Device = ctx.device;
    info.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(ctx.device, ctx.window);
    info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    if (!ImGui_ImplSDLGPU3_Init(&info))
    {
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        CloseGpuDialog(ctx);
        return false;
    }
    ctx.ok = true;
    return true;
}

void RenderGpuDialogFrame(GpuDialogContext& ctx)
{
    ImGui::Render();
    ImDrawData* dd = ImGui::GetDrawData();
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(ctx.device);
    if (cmd == nullptr)
    {
        return;
    }
    SDL_GPUTexture* swapchain = nullptr;
    const SDL_WindowFlags wflags = SDL_GetWindowFlags(ctx.window);
    if ((wflags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0U &&
        SDL_AcquireGPUSwapchainTexture(cmd, ctx.window, &swapchain, nullptr, nullptr) &&
        swapchain != nullptr)
    {
        ImGui_ImplSDLGPU3_PrepareDrawData(dd, cmd);
        SDL_GPUColorTargetInfo target{};
        target.texture = swapchain;
        target.clear_color = {theme::kBackdropOpaque.x, theme::kBackdropOpaque.y,
                              theme::kBackdropOpaque.z, 1.0F};
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
        ImGui_ImplSDLGPU3_RenderDrawData(dd, cmd, pass);
        SDL_EndGPURenderPass(pass);
    }
    SDL_SubmitGPUCommandBuffer(cmd);
}

PadDeviceState SampleLauncherPads(const std::vector<SDL_Gamepad*>& pads)
{
    PadDeviceState out{};
    static constexpr std::array<std::pair<SDL_GamepadButton, PadToken>, 15> kMap = {{
        {SDL_GAMEPAD_BUTTON_SOUTH, PadToken::South},
        {SDL_GAMEPAD_BUTTON_EAST, PadToken::East},
        {SDL_GAMEPAD_BUTTON_WEST, PadToken::West},
        {SDL_GAMEPAD_BUTTON_NORTH, PadToken::North},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, PadToken::DpadUp},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, PadToken::DpadDown},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, PadToken::DpadLeft},
        {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, PadToken::DpadRight},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, PadToken::LeftShoulder},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, PadToken::RightShoulder},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, PadToken::LeftStick},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, PadToken::RightStick},
        {SDL_GAMEPAD_BUTTON_START, PadToken::Start},
        {SDL_GAMEPAD_BUTTON_BACK, PadToken::Back},
        {SDL_GAMEPAD_BUTTON_GUIDE, PadToken::Guide},
    }};
    for (SDL_Gamepad* pad : pads)
    {
        if (pad == nullptr || !SDL_GamepadConnected(pad))
        {
            continue;
        }
        for (const auto& [src, dst] : kMap)
        {
            if (SDL_GetGamepadButton(pad, src))
            {
                out.buttons[static_cast<std::size_t>(dst)] = true;
            }
        }
        out.left_x = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX)) / kAxisMax;
        out.left_y = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY)) / kAxisMax;
        out.left_trigger =
            static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)) / kAxisMax;
        out.right_trigger =
            static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) / kAxisMax;
    }
    return out;
}

enum class LauncherTab : std::uint8_t
{
    Video = 0,
    Audio = 1,
    Gameplay = 2,
    Controls = 3,
    Count = 4,
};

struct LauncherState
{
    Pick pick;
    std::string shown;
    bool has_error = false;
    bool dragging = false;
    bool show_settings = false;
    LauncherTab settings_tab = LauncherTab::Video;
    Settings local_settings{};
    Settings* settings = nullptr;
    std::filesystem::path settings_file;
    Keybindings bindings = DefaultKeybindings();
    RebindState rebind{};
    bool accepted = false;
    bool quit = false;
};

void OpenDiscFileDialog(SDL_Window* window, Pick& pick)
{
    static constexpr SDL_DialogFileFilter kFilters[] = {{"Disc image", "cue;bin;iso"}};
    if (!pick.open.exchange(true))
    {
        SDL_ShowOpenFileDialog(OnPicked, &pick, window, kFilters, 1, nullptr, false);
    }
}

void OpenDiscFolderDialog(SDL_Window* window, Pick& pick)
{
    if (!pick.open.exchange(true))
    {
        SDL_ShowOpenFolderDialog(OnPicked, &pick, window, nullptr, false);
    }
}

void DrawDropZoneContents(GpuDialogContext& ctx, LauncherState& st)
{
    PushUiFont(ctx.fonts.semibold);
    const ImVec4 heading_col = st.dragging ? theme::kAccent : theme::kTextPrimary;
    const char* heading = st.dragging ? "Release to verify disc image..."
                                      : "Drop a .cue disc image or extracted folder anywhere";
    ImGui::TextColored(heading_col, "%s", heading);
    PopUiFont(ctx.fonts.semibold);
    ImGui::Dummy(ImVec2(0.0F, kSmallGap));
    if (!st.shown.empty())
    {
        const ImVec4 text_col = st.has_error ? theme::kDanger : theme::kTextSecondary;
        ImGui::PushStyleColor(ImGuiCol_Text, text_col);
        ImGui::TextWrapped("%s", st.shown.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::Dummy(ImVec2(0.0F, kMedGap));
    if (DrawPrimaryButton("Browse Disc (.cue)", ImVec2(kBtnWidth, kBtnHeight)))
    {
        OpenDiscFileDialog(ctx.window, st.pick);
    }
    ImGui::SameLine(0.0F, kBtnGap);
    if (DrawSecondaryButton("Browse Folder", ImVec2(kBtnWidth, kBtnHeight)))
    {
        OpenDiscFolderDialog(ctx.window, st.pick);
    }
}

void DrawDropZoneCard(GpuDialogContext& ctx, LauncherState& st)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kDropBoxPad, kDropBoxPad));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, kDropRounding);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, st.dragging ? theme::kAccentTint : theme::kCard);
    ImGui::PushStyleColor(ImGuiCol_Border, st.dragging ? theme::kAccent : theme::kBorder);
    if (ImGui::BeginChild("##drop_zone", ImVec2(0.0F, 0.0F),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
    {
        DrawDropZoneContents(ctx, st);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

void DrawLauncherFooter(LauncherState& st)
{
    ImGui::Dummy(ImVec2(0.0F, kMedGap));
    if (DrawSecondaryButton("Settings"))
    {
        st.show_settings = true;
    }
    ImGui::SameLine();
    if (DrawDangerButton("Quit"))
    {
        st.quit = true;
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    const std::string hints = std::format("  {} / Enter: Browse  •  F: Folder  •  {} / Esc: Quit",
                                          glyphs::kPsCross, glyphs::kPsCircle);
    ImGui::TextColored(theme::kTextMuted, "%s", hints.c_str());
}

void DrawLauncherHome(GpuDialogContext& ctx, const Game& game, LauncherState& st)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float card_w = std::min(kCardMaxW, display.x - (kCardPad * kDouble));
    ImGui::SetNextWindowPos(ImVec2(display.x * kHalf, display.y * kHalf), ImGuiCond_Always,
                            ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSize(ImVec2(card_w, 0.0F), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kCardPad, kCardPad));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, kCardRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0F);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::kRail);
    ImGui::PushStyleColor(ImGuiCol_Border, st.dragging ? theme::kAccent : theme::kBorder);

    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
    if (ImGui::Begin("##launcher_card", nullptr, kFlags))
    {
        const std::string badge =
            std::format("PLAYSTATION PORT  •  {} ({})", game.serial, game.region);
        DrawBadgePill(badge.c_str(), theme::kAccentTint, theme::kAccent);
        ImGui::Dummy(ImVec2(0.0F, kSmallGap));
        PushUiFont(ctx.fonts.title);
        std::string upper_title(game.title);
        for (char& ch : upper_title)
        {
            if (ch >= 'a' && ch <= 'z')
            {
                ch = static_cast<char>(ch - ('a' - 'A'));
            }
        }
        ImGui::TextColored(theme::kTextPrimary, "%s", upper_title.c_str());
        PopUiFont(ctx.fonts.title);
        const std::string prompt = std::format(
            "Provide your own legal {} disc image or extracted folder to begin.", game.title);
        ImGui::TextColored(theme::kTextSecondary, "%s", prompt.c_str());
        DrawHairlineDivider();
        DrawDropZoneCard(ctx, st);
        DrawLauncherFooter(st);
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(kWindowStyleVars);
}

void DrawLauncherSettingsRail(GpuDialogContext& ctx, LauncherState& st)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::kRail);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kMedGap, kCardPad));
    if (ImGui::BeginChild("##l_rail", ImVec2(kSettingsRailW, 0.0F), ImGuiChildFlags_Borders))
    {
        PushUiFont(ctx.fonts.semibold);
        ImGui::TextColored(theme::kTextPrimary, "PRE-BOOT SETTINGS");
        PopUiFont(ctx.fonts.semibold);
        DrawHairlineDivider();
        static constexpr std::array<const char*, static_cast<std::size_t>(LauncherTab::Count)>
            kTabs = {"Video", "Audio", "Gameplay", "Controls"};
        for (std::size_t i = 0; i < kTabs.size(); ++i)
        {
            const auto tab = static_cast<LauncherTab>(i);
            if (DrawRailItem(kTabs[i], st.settings_tab == tab, kNavBtnH))
            {
                st.settings_tab = tab;
            }
        }
        ImGui::Dummy(ImVec2(0.0F, kMedGap));
        if (DrawSecondaryButton("Back to Launcher", ImVec2(-1.0F, kNavBtnH)))
        {
            st.rebind.Cancel();
            st.show_settings = false;
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void DrawLauncherControlsTab(GpuDialogContext& ctx, LauncherState& st)
{
    bool reset_req = false;
    if (DrawControlsAndHelpView(ctx.fonts, st.bindings, st.rebind, reset_req))
    {
        (void)SaveKeybindingsFile(st.settings_file, st.bindings);
    }
    if (reset_req)
    {
        st.bindings = DefaultKeybindings();
        st.rebind.Cancel();
        (void)SaveKeybindingsFile(st.settings_file, st.bindings);
    }
}

void DrawLauncherSettingsBody(GpuDialogContext& ctx, LauncherState& st)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kCardPad, kCardPad));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
    if (ImGui::BeginChild("##l_body", ImVec2(0.0F, 0.0F), ImGuiChildFlags_None))
    {
        bool changed = false;
        switch (st.settings_tab)
        {
        case LauncherTab::Video:
            changed = DrawVideoSettingsView(ctx.fonts, *st.settings);
            break;
        case LauncherTab::Audio:
            changed = DrawAudioSettingsView(ctx.fonts, *st.settings);
            break;
        case LauncherTab::Gameplay:
            DrawSectionHeader(ctx.fonts, "Gameplay Settings",
                              "Fast-forward speed and rewind history budget.");
            changed = DrawGameplaySettingsCard(ctx.fonts, *st.settings, nullptr);
            break;
        case LauncherTab::Controls:
        case LauncherTab::Count:
            DrawLauncherControlsTab(ctx, st);
            break;
        }
        if (changed)
        {
            (void)SaveSettings(st.settings_file, *st.settings);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void DrawLauncherSettings(GpuDialogContext& ctx, LauncherState& st)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F), ImGuiCond_Always);
    ImGui::SetNextWindowSize(display, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));

    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
    if (ImGui::Begin("##launcher_settings", nullptr, kFlags))
    {
        DrawLauncherSettingsRail(ctx, st);
        ImGui::SameLine(0.0F, 0.0F);
        DrawLauncherSettingsBody(ctx, st);
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

bool HandleLauncherDropEvent(const SDL_Event& event, LauncherState& st,
                             std::optional<std::filesystem::path>& candidate)
{
    if (event.type == SDL_EVENT_DROP_BEGIN)
    {
        st.dragging = true;
        return false;
    }
    if (event.type == SDL_EVENT_DROP_COMPLETE)
    {
        st.dragging = false;
        return false;
    }
    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data != nullptr)
    {
        st.dragging = false;
        candidate = std::filesystem::path(event.drop.data);
        return true;
    }
    return false;
}

void HandleLauncherKeyEvent(GpuDialogContext& ctx, const SDL_Event& event, LauncherState& st)
{
    if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat)
    {
        return;
    }
    if (event.key.scancode == SDL_SCANCODE_ESCAPE)
    {
        if (st.show_settings)
        {
            st.show_settings = false;
        }
        else
        {
            st.quit = true;
        }
    }
    else if (!st.show_settings && event.key.scancode == SDL_SCANCODE_F)
    {
        OpenDiscFolderDialog(ctx.window, st.pick);
    }
}

void DrainPickedCandidate(Pick& pick, std::optional<std::filesystem::path>& candidate)
{
    const std::scoped_lock lock(pick.mutex);
    if (pick.chosen)
    {
        candidate = std::exchange(pick.chosen, std::nullopt);
    }
}

void HandleSingleLauncherEvent(GpuDialogContext& ctx, const SDL_Event& event, LauncherState& st,
                               std::optional<std::filesystem::path>& candidate)
{
    if (event.type == SDL_EVENT_QUIT)
    {
        st.quit = true;
        return;
    }
    if (event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED)
    {
        const float scale = SDL_GetWindowDisplayScale(ctx.window);
        ApplyRpgTheme(scale > 0.0F ? scale : 1.0F);
    }
    if (HandleLauncherDropEvent(event, st, candidate))
    {
        return;
    }
    if (st.rebind.active)
    {
        if (st.rebind.HandleSdlEvent(&event, st.bindings))
        {
            (void)SaveKeybindingsFile(st.settings_file, st.bindings);
        }
        return;
    }
    ImGui_ImplSDL3_ProcessEvent(&event);
    HandleLauncherKeyEvent(ctx, event, st);
}

void PumpLauncherGpuEvents(GpuDialogContext& ctx, LauncherState& st,
                           std::optional<std::filesystem::path>& candidate)
{
    for (SDL_Event event; SDL_PollEvent(&event);)
    {
        HandleSingleLauncherEvent(ctx, event, st, candidate);
    }
    DrainPickedCandidate(st.pick, candidate);
}

enum class GpuAskResult : std::uint8_t
{
    Accepted,
    Cancelled,
    InitFailed,
};

void RenderLauncherFrame(GpuDialogContext& ctx, const Game& game, LauncherState& st)
{
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    DrawBackdropVignette(ImGui::GetBackgroundDrawList(), ImGui::GetIO().DisplaySize, 1.0F, true);
    if (st.show_settings)
    {
        DrawLauncherSettings(ctx, st);
    }
    else
    {
        DrawLauncherHome(ctx, game, st);
    }
    RenderGpuDialogFrame(ctx);
}

GpuAskResult AskForDiscGpu(const Game& game, std::string_view message, const DiscCheck& check,
                           const std::filesystem::path& settings_file, Settings* settings)
{
    GpuDialogContext ctx{};
    if (!InitGpuDialog(ctx, game.title, kLauncherWidth, kLauncherHeight, true))
    {
        return GpuAskResult::InitFailed;
    }
    LauncherState st{};
    st.shown = std::string(message);
    st.settings_file = settings_file;
    st.local_settings = settings != nullptr ? *settings : ReadSettings(settings_file);
    st.settings = settings != nullptr ? settings : &st.local_settings;
    std::string kb_err;
    (void)LoadKeybindingsFile(settings_file, st.bindings, kb_err);

    while (!st.quit && !st.accepted)
    {
        std::optional<std::filesystem::path> candidate;
        PumpLauncherGpuEvents(ctx, st, candidate);
        if (st.rebind.active &&
            st.rebind.PollGamepadCapture(SampleLauncherPads(ctx.gamepads), st.bindings))
        {
            (void)SaveKeybindingsFile(st.settings_file, st.bindings);
        }
        if (candidate)
        {
            st.shown = check(*candidate);
            st.accepted = st.shown.empty();
            st.has_error = !st.accepted;
        }
        RenderLauncherFrame(ctx, game, st);
        SDL_Delay(kPollIntervalMs);
    }
    CloseGpuDialog(ctx);
    return st.accepted ? GpuAskResult::Accepted : GpuAskResult::Cancelled;
}

std::vector<std::string> Wrap(std::string_view text)
{
    std::vector<std::string> lines;
    std::istringstream words{std::string(text)};
    std::string line;
    for (std::string word; words >> word;)
    {
        if (!line.empty() && line.size() + 1 + word.size() > kLineChars)
        {
            lines.push_back(line);
            line.clear();
        }
        line += (line.empty() ? "" : " ") + word;
    }
    if (!line.empty())
    {
        lines.push_back(line);
    }
    return lines;
}

void DrawFallback(SDL_Renderer* renderer, const Game& game, std::string_view message)
{
    SDL_SetRenderDrawColor(renderer, kBgColor.r, kBgColor.g, kBgColor.b, kBgColor.a);
    SDL_RenderClear(renderer);
    SDL_SetRenderScale(renderer, kTextScale, kTextScale);
    float y = kMargin;
    SDL_SetRenderDrawColor(renderer, kTextColor.r, kTextColor.g, kTextColor.b, kTextColor.a);
    const std::string line0 = std::format("Drop your {} disc here,", game.title);
    for (const std::string_view line :
         {std::string_view(line0), std::string_view("or press Enter to browse."),
          std::string_view("Press F to pick a folder of extracted files.")})
    {
        SDL_RenderDebugText(renderer, kMargin, y, std::string(line).c_str());
        y += kLineHeight;
    }
    y += kLineHeight;
    SDL_SetRenderDrawColor(renderer, kHintColor.r, kHintColor.g, kHintColor.b, kHintColor.a);
    for (const std::string& line : Wrap(message))
    {
        SDL_RenderDebugText(renderer, kMargin, y, line.c_str());
        y += kLineHeight;
    }
    SDL_RenderPresent(renderer);
}

void PumpFallbackEvents(SDL_Window* window, Pick& pick, bool& quit,
                        std::optional<std::filesystem::path>& candidate)
{
    for (SDL_Event event; SDL_PollEvent(&event);)
    {
        if (event.type == SDL_EVENT_QUIT)
        {
            quit = true;
        }
        else if (event.type == SDL_EVENT_KEY_DOWN)
        {
            if (event.key.key == SDLK_ESCAPE)
            {
                quit = true;
            }
            else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER)
            {
                OpenDiscFileDialog(window, pick);
            }
            else if (event.key.key == SDLK_F)
            {
                OpenDiscFolderDialog(window, pick);
            }
        }
        else if (event.type == SDL_EVENT_DROP_FILE && event.drop.data != nullptr)
        {
            candidate = std::filesystem::path(event.drop.data);
        }
    }
    DrainPickedCandidate(pick, candidate);
}

bool AskForDiscFallback(const Game& game, std::string_view message, const DiscCheck& check)
{
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    {
        core::Log::Warn("video", "cannot open a window to ask for the disc: {}", SDL_GetError());
        return false;
    }
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    if (!SDL_CreateWindowAndRenderer(std::string(game.title).c_str(), kFallbackWidth,
                                     kFallbackHeight, 0, &window, &renderer))
    {
        core::Log::Warn("video", "cannot open a window to ask for the disc: {}", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return false;
    }
    Pick pick;
    std::string shown(message);
    bool accepted = false;
    bool quit = false;
    while (!quit && !accepted)
    {
        std::optional<std::filesystem::path> candidate;
        PumpFallbackEvents(window, pick, quit, candidate);
        if (candidate)
        {
            shown = check(*candidate);
            accepted = shown.empty();
        }
        DrawFallback(renderer, game, shown);
        SDL_Delay(kPollIntervalMs);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return accepted;
}

void PollFatalEvents(bool& done)
{
    for (SDL_Event event; SDL_PollEvent(&event);)
    {
        ImGui_ImplSDL3_ProcessEvent(&event);
        const bool key_close =
            event.type == SDL_EVENT_KEY_DOWN && (event.key.scancode == SDL_SCANCODE_ESCAPE ||
                                                 event.key.scancode == SDL_SCANCODE_RETURN);
        if (event.type == SDL_EVENT_QUIT || key_close)
        {
            done = true;
        }
    }
}

void DrawFatalCard(GpuDialogContext& ctx, const Game& game, std::string_view sentence,
                   const std::filesystem::path& log_path, bool& done)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    DrawBackdropVignette(ImGui::GetBackgroundDrawList(), display, 1.0F, true);
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0.0F, 0.0F),
                                                  ImVec2(display.x, kAccentBarH),
                                                  ImGui::ColorConvertFloat4ToU32(theme::kDanger));

    ImGui::SetNextWindowPos(ImVec2(display.x * kHalf, display.y * kHalf), ImGuiCond_Always,
                            ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSize(ImVec2(display.x - (kCardPad * kDouble), 0.0F), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kCardPad, kCardPad));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, kCardRounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0F);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::kRail);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::kDanger);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
    if (ImGui::Begin("##fatal_card", nullptr, kFlags))
    {
        DrawBadgePill("STARTUP ERROR",
                      ImVec4(theme::kDanger.x, theme::kDanger.y, theme::kDanger.z, kErrorTintAlpha),
                      theme::kDanger);
        ImGui::Dummy(ImVec2(0.0F, kSmallGap));
        PushUiFont(ctx.fonts.title);
        const std::string heading = std::format("Unable to Start {}", game.title);
        ImGui::TextColored(theme::kTextPrimary, "%s", heading.c_str());
        PopUiFont(ctx.fonts.title);
        ImGui::Dummy(ImVec2(0.0F, kSmallGap));
        const std::string body(sentence);
        ImGui::TextWrapped("%s", body.c_str());
        if (!log_path.empty())
        {
            ImGui::Dummy(ImVec2(0.0F, kSmallGap));
            ImGui::TextColored(theme::kTextSecondary, "Log file: %s", log_path.string().c_str());
        }
        ImGui::Dummy(ImVec2(0.0F, kMedGap));
        if (DrawPrimaryButton("Close", ImVec2(kBtnWidth * kHalf, kBtnHeight)))
        {
            done = true;
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(kWindowStyleVars);
}

bool ShowFatalGpu(const Game& game, std::string_view sentence,
                  const std::filesystem::path& log_path)
{
    GpuDialogContext ctx{};
    if (!InitGpuDialog(ctx, game.title, kFatalWidth, kFatalHeight, false))
    {
        return false;
    }
    bool done = false;
    while (!done)
    {
        PollFatalEvents(done);
        ImGui_ImplSDLGPU3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        DrawFatalCard(ctx, game, sentence, log_path, done);
        RenderGpuDialogFrame(ctx);
        SDL_Delay(kPollIntervalMs);
    }
    CloseGpuDialog(ctx);
    return true;
}

}

std::optional<std::string> SerialInSystemCnf(std::string_view text)
{
    for (std::size_t at = 0; at < text.size(); ++at)
    {
        if (FitsSerial(text, at))
        {
            return std::format("{}-{}{}", text.substr(at, kSerialLetters),
                               text.substr(at + kSerialLetters + 1, kSerialMidDigits),
                               text.substr(at + kSerialTailOffset, kSerialTailDigits));
        }
    }
    return std::nullopt;
}

std::string WrongDiscSentence(const std::optional<std::string>& found, const Game& game,
                              std::string_view reason)
{
    if (!found)
    {
        return std::format("This is not a PlayStation disc. Drop your {} ({}, {}) "
                           "disc image or its extracted folder.",
                           game.title, game.region, game.serial);
    }
    if (*found != game.serial)
    {
        return std::format("This is {}, but this build plays {} ({}, {}). Drop "
                           "that disc instead.",
                           *found, game.title, game.region, game.serial);
    }
    return std::format("This disc is not the supported release ({}): {}. It may be damaged; make "
                       "the image again.",
                       game.serial, reason);
}

std::filesystem::path ExecutableDir()
{
    const char* base = SDL_GetBasePath();
    return base != nullptr ? std::filesystem::path(base) : std::filesystem::path{};
}

bool IsPortableMode()
{
    std::error_code ec;
    const std::filesystem::path exe_dir = ExecutableDir();
    return !exe_dir.empty() && std::filesystem::exists(exe_dir / kPortableMarker, ec);
}

std::filesystem::path SettingsDir(std::string_view config_name)
{
    std::error_code ec;
    const std::string settings_file = std::format("{}.toml", config_name);
    std::filesystem::path exe_dir = ExecutableDir();
    if (!exe_dir.empty() && (std::filesystem::exists(exe_dir / kPortableMarker, ec) ||
                             std::filesystem::exists(exe_dir / settings_file, ec)))
    {
        return exe_dir;
    }

    const std::string pref_app = std::format("{}-port", config_name);
    std::unique_ptr<char, decltype(&SDL_free)> pref(SDL_GetPrefPath("", pref_app.c_str()),
                                                    SDL_free);
    return pref ? std::filesystem::path(pref.get()) : std::filesystem::path{};
}

bool AskForDisc(const Game& game, std::string_view message, const DiscCheck& check,
                const std::filesystem::path& settings_file, Settings* settings)
{
    if (WindowlessDriver())
    {
        return false;
    }
    const GpuAskResult result = AskForDiscGpu(game, message, check, settings_file, settings);
    if (result != GpuAskResult::InitFailed)
    {
        return result == GpuAskResult::Accepted;
    }
    return AskForDiscFallback(game, message, check);
}

void ShowFatal(const Game& game, std::string_view sentence)
{
    const auto log = core::Log::Path();
    if (!WindowlessDriver() && ShowFatalGpu(game, sentence, log))
    {
        return;
    }
    std::string text(sentence);
    if (!log.empty())
    {
        text += "\n\nDetails are in " + log.string();
    }
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, std::string(game.title).c_str(), text.c_str(),
                             nullptr);
}

}
