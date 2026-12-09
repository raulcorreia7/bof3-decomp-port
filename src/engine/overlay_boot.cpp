#include "psx/host_platform.h"
#include "psx/video.h"

#include "core/log.h"
#include "core/raii.h"
#include "engine/game.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/overlay_internal.h"
#include "engine/ui_theme.h"
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_stdinc.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace engine
{
namespace
{
constexpr std::string_view kSerialShape = "AAAA_000.00";
constexpr std::size_t kSerialLetters = 4U;
constexpr std::size_t kSerialMidDigits = 3U;
constexpr std::size_t kSerialTailOffset = 9U;
constexpr std::size_t kSerialTailDigits = 2U;

void OnBootDialogResult(void* userdata, const char* const* filelist, int filter)
{
    (void)filter;
    auto* boot = static_cast<BootPromptState*>(userdata);
    if (boot == nullptr || filelist == nullptr || filelist[0] == nullptr)
    {
        return;
    }
    const std::scoped_lock lock(boot->dialog_mutex);
    boot->pending_path = filelist[0];
}

void DrawBootPickerButtons()
{
    constexpr float kButtonHeight = 36.0F;
    static constexpr std::array<SDL_DialogFileFilter, 2> kFilters = {{
        {"PlayStation disc images", "cue;bin;iso;img"},
        {"All files", "*"},
    }};
    OverlayState& ov = overlay_detail::Ov();
    if (DrawPrimaryButton("Choose Disc Image...", ImVec2(0.0F, kButtonHeight)))
    {
        SDL_ShowOpenFileDialog(OnBootDialogResult, &ov.boot, ov.window, kFilters.data(),
                               static_cast<int>(kFilters.size()), nullptr, false);
    }
    ImGui::SameLine();
    if (DrawSecondaryButton("Choose Folder...", ImVec2(0.0F, kButtonHeight)))
    {
        SDL_ShowOpenFolderDialog(OnBootDialogResult, &ov.boot, ov.window, nullptr, false);
    }
    ImGui::SameLine();
    if (DrawDangerButton("Exit", ImVec2(0.0F, kButtonHeight)))
    {
        ov.boot.dismissed = true;
    }
}

void DrawBootFatalButtons()
{
    constexpr float kButtonHeight = 36.0F;
    OverlayState& ov = overlay_detail::Ov();
    if (!ov.boot.log_path.empty())
    {
        if (DrawSecondaryButton("Copy Log Path", ImVec2(0.0F, kButtonHeight)))
        {
            SDL_SetClipboardText(ov.boot.log_path.c_str());
        }
        ImGui::SameLine();
    }
    if (DrawPrimaryButton("Close", ImVec2(0.0F, kButtonHeight)))
    {
        ov.boot.dismissed = true;
    }
}

void DrawBootPromptBar(bool is_fatal)
{
    const OverlayState& ov = overlay_detail::Ov();
    if (is_fatal)
    {
        const std::array<PromptHint, 2> hints = {{
            {"Enter", "Close"},
            {"Esc", "Exit"},
        }};
        DrawPromptBar(ov.fonts, hints);
        return;
    }
    const std::array<PromptHint, 3> hints = {{
        {"Drop", "Disc / Folder"},
        {"Enter", "Browse"},
        {"Esc", "Exit"},
    }};
    DrawPromptBar(ov.fonts, hints);
}

void DrawBootCardBody(std::string_view heading, std::string_view subtitle, std::string_view message,
                      bool is_fatal)
{
    constexpr float kStripeHeight = 3.0F;
    const OverlayState& ov = overlay_detail::Ov();
    const ImVec2 wp = ImGui::GetWindowPos();
    const ImVec2 ws = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled(
        wp, ImVec2(wp.x + ws.x, wp.y + kStripeHeight),
        ImGui::ColorConvertFloat4ToU32(is_fatal ? theme::kDanger : theme::kAccent));
    PushUiFont(ov.fonts.title);
    ImGui::TextUnformatted(heading.data(), heading.data() + heading.size());
    PopUiFont(ov.fonts.title);
    if (!subtitle.empty())
    {
        ImGui::TextDisabled("%.*s", static_cast<int>(subtitle.size()), subtitle.data());
    }
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0.0F);
    ImGui::TextUnformatted(message.data(), message.data() + message.size());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    DrawHairlineDivider();
    ImGui::Spacing();
    if (is_fatal)
    {
        DrawBootFatalButtons();
    }
    else
    {
        DrawBootPickerButtons();
    }
}

bool MatchesSerialShape(char shape, char c)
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
    for (std::size_t i = 0U; i < kSerialShape.size(); ++i)
    {
        if (!MatchesSerialShape(kSerialShape[i], text[at + i]))
        {
            return false;
        }
    }
    return true;
}

bool WindowlessVideoDriver()
{
    const char* driver = std::getenv("SDL_VIDEO_DRIVER");
    return driver != nullptr &&
           (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
}

}

namespace overlay_detail
{

void HandleBootSdlEvent(const SDL_Event& event)
{
    OverlayState& ov = Ov();
    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data != nullptr &&
        ov.boot_phase == BootPhase::Picker)
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        ov.boot.pending_path = event.drop.data;
    }
    else if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE)
    {
        ov.boot.dismissed = true;
    }
    if (ov.gpu_ready)
    {
        ImGui_ImplSDL3_ProcessEvent(&event);
    }
}

void DrawBootCardFrame(std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal)
{
    constexpr float kMinCardWidth = 340.0F;
    constexpr float kMaxCardWidth = 580.0F;
    constexpr float kCardWidthFrac = 0.72F;
    constexpr float kCardPad = 24.0F;
    constexpr float kCardMargin = 24.0F;
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_AlwaysAutoResize;

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    DrawBackdropVignette(ImGui::GetBackgroundDrawList(), display, 1.0F, true);
    const float max_w = std::max(kMinCardWidth, display.x - (kCardMargin * 2.0F));
    const float card_w =
        std::clamp(display.x * kCardWidthFrac, kMinCardWidth, std::min(kMaxCardWidth, max_w));
    const float usable_h = std::max(1.0F, display.y - kFooterBarHeight);
    ImGui::SetNextWindowPos(ImVec2(display.x * kHalf, usable_h * kHalf), ImGuiCond_Always,
                            ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSizeConstraints(ImVec2(card_w, 0.0F),
                                        ImVec2(card_w, std::max(1.0F, usable_h - kCardMargin)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kCardPad, kCardPad));
    if (ImGui::Begin("##boot_card", nullptr, kFlags))
    {
        DrawBootCardBody(heading, subtitle, message, is_fatal);
    }
    ImGui::End();
    ImGui::PopStyleVar();
    DrawBootPromptBar(is_fatal);
}

}

bool RunBootDiscPicker(const Game& game, std::string_view message, const DiscCheck& check)
{
    std::unique_ptr<OverlayController> owned;
    if (overlay_detail::ActiveOverlay() == nullptr)
    {
        psx::SetHeadlessMode(false);
        const std::string title(game.title);
        psx::SetWindowTitle(title.c_str());
        owned = std::make_unique<OverlayController>();
        OverlayConfig cfg{};
        cfg.game = &game;
        owned->Install(cfg);
    }
    OverlayState& ov = overlay_detail::Ov();
    auto reset_phase = core::MakeScopeExit([&ov]() { ov.boot_phase = BootPhase::Running; });
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = game.title;
    ov.boot.subtitle = std::format("{} ({})", game.region, game.serial);
    ov.boot.message =
        message.empty()
            ? std::format("Drop your {} ({}, {}) disc image or extracted folder onto this window.",
                          game.title, game.region, game.serial)
            : std::string(message);
    ov.boot.log_path.clear();
    ov.boot.check = &check;
    ov.boot.accepted = false;
    ov.boot.dismissed = false;

    while (!ov.boot.accepted && !ov.boot.dismissed && !psx::QuitRequested())
    {
        psx::PollHostEvents();
        std::filesystem::path candidate;
        {
            const std::scoped_lock lock(ov.boot.dialog_mutex);
            candidate = std::exchange(ov.boot.pending_path, {});
        }
        if (!candidate.empty() && check)
        {
            const std::string err = check(candidate);
            if (err.empty())
            {
                ov.boot.accepted = true;
                break;
            }
            ov.boot.message = err;
        }
        psx::PresentPausedFrame();
    }
    return ov.boot.accepted;
}

void RunBootFatal(const Game& game, std::string_view sentence,
                  const std::filesystem::path& log_path)
{
    std::unique_ptr<OverlayController> owned;
    if (overlay_detail::ActiveOverlay() == nullptr)
    {
        psx::SetHeadlessMode(false);
        const std::string title(game.title);
        psx::SetWindowTitle(title.c_str());
        owned = std::make_unique<OverlayController>();
        OverlayConfig cfg{};
        cfg.game = &game;
        owned->Install(cfg);
    }
    OverlayState& ov = overlay_detail::Ov();
    auto reset_phase = core::MakeScopeExit([&ov]() { ov.boot_phase = BootPhase::Running; });
    ov.boot_phase = BootPhase::Fatal;
    ov.boot.title = std::format("{} cannot start", game.title);
    ov.boot.subtitle = std::format("{} ({})", game.region, game.serial);
    ov.boot.message = std::string(sentence);
    ov.boot.log_path = log_path.string();
    ov.boot.check = nullptr;
    ov.boot.accepted = false;
    ov.boot.dismissed = false;

    while (!ov.boot.dismissed && !psx::QuitRequested())
    {
        psx::PollHostEvents();
        psx::PresentPausedFrame();
    }
}

std::optional<std::string> SerialInSystemCnf(std::string_view text)
{
    for (std::size_t at = 0U; at < text.size(); ++at)
    {
        if (FitsSerial(text, at))
        {
            return std::format("{}-{}{}", text.substr(at, kSerialLetters),
                               text.substr(at + kSerialLetters + 1U, kSerialMidDigits),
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
    constexpr std::string_view kPortableMarker = "portable.txt";
    std::error_code ec;
    std::filesystem::path exe_dir = ExecutableDir();
    return !exe_dir.empty() && std::filesystem::exists(exe_dir / kPortableMarker, ec);
}

std::filesystem::path SettingsDir(std::string_view config_name)
{
    struct SdlFreeDeleter
    {
        void operator()(char* ptr) const noexcept { SDL_free(ptr); }
    };

    constexpr std::string_view kPortableMarker = "portable.txt";
    std::error_code ec;
    const std::string settings_file = std::format("{}.toml", config_name);
    std::filesystem::path exe_dir = ExecutableDir();
    if (!exe_dir.empty() && (std::filesystem::exists(exe_dir / kPortableMarker, ec) ||
                             std::filesystem::exists(exe_dir / settings_file, ec)))
    {
        return exe_dir;
    }
    const std::string pref_app = std::format("{}-port", config_name);
    const core::UniqueHandle<char, SdlFreeDeleter> pref(SDL_GetPrefPath("", pref_app.c_str()));
    return pref ? std::filesystem::path(pref.get()) : std::filesystem::path{};
}

bool AskForDisc(const Game& game, std::string_view message, const DiscCheck& check,
                [[maybe_unused]] const std::filesystem::path& settings_file,
                [[maybe_unused]] Settings* settings)
{
    if (WindowlessVideoDriver())
    {
        return false;
    }
    return RunBootDiscPicker(game, message, check);
}

void ShowFatal(const Game& game, std::string_view sentence)
{
    const auto log = core::Log::Path();
    if (!WindowlessVideoDriver())
    {
        RunBootFatal(game, sentence, log);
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
