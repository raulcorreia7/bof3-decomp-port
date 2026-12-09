#include "psx/host_platform.h"
#include "psx/video.h"

#include "core/log.h"
#include "core/raii.h"
#include "engine/game.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/overlay_internal.h"
#include "engine/ui/canvas.h"
#include "engine/ui/prompts.h"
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
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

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

void PickDisc()
{
    static constexpr std::array<SDL_DialogFileFilter, 2> kFilters = {{
        {"PlayStation disc images", "cue;bin;iso;img"},
        {"All files", "*"},
    }};
    OverlayState& ov = overlay_detail::Ov();
    SDL_ShowOpenFileDialog(OnBootDialogResult, &ov.boot, ov.window, kFilters.data(),
                           static_cast<int>(kFilters.size()), nullptr, false);
}

void PickFolder()
{
    OverlayState& ov = overlay_detail::Ov();
    SDL_ShowOpenFolderDialog(OnBootDialogResult, &ov.boot, ov.window, nullptr, false);
}

void Dismiss()
{
    overlay_detail::Ov().boot.dismissed = true;
}

void CopyLogPath()
{
    SDL_SetClipboardText(overlay_detail::Ov().boot.log_path.c_str());
}

struct BootButton
{
    const char* label;
    void (*run)();
};

std::vector<BootButton> BootButtons(bool is_fatal)
{
    if (!is_fatal)
    {
        return {{"Choose Disc Image", PickDisc}, {"Choose Folder", PickFolder}, {"Exit", Dismiss}};
    }
    std::vector<BootButton> out;
    if (!overlay_detail::Ov().boot.log_path.empty())
    {
        out.push_back({"Copy Log Path", CopyLogPath});
    }
    out.push_back({"Close", Dismiss});
    return out;
}

std::vector<std::string> WrapLines(const ui::Canvas& c, std::string_view text, float size,
                                   float max_w)
{
    std::vector<std::string> lines;
    std::string line;
    std::string word;
    const auto flush_word = [&]
    {
        const std::string next = line.empty() ? word : line + " " + word;
        if (!line.empty() && c.Measure(next, size).x > max_w)
        {
            lines.push_back(line);
            line = word;
        }
        else
        {
            line = next;
        }
        word.clear();
    };
    for (const char ch : text)
    {
        if (ch == ' ' || ch == '\n')
        {
            if (!word.empty())
            {
                flush_word();
            }
            if (ch == '\n')
            {
                lines.push_back(line);
                line.clear();
            }
        }
        else
        {
            word += ch;
        }
    }
    if (!word.empty())
    {
        flush_word();
    }
    if (!line.empty())
    {
        lines.push_back(line);
    }
    for (std::string& l : lines)
    {
        l = c.Fit(l, size, max_w);
    }
    return lines;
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
    else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
    {
        const bool picker = ov.boot_phase == BootPhase::Picker;
        if (event.key.key == SDLK_ESCAPE || (!picker && event.key.key == SDLK_RETURN))
        {
            Dismiss();
        }
        else if (picker && event.key.key == SDLK_RETURN)
        {
            PickDisc();
        }
        else if (picker && event.key.key == SDLK_F)
        {
            PickFolder();
        }
    }
    if (ov.gpu_ready)
    {
        ImGui_ImplSDL3_ProcessEvent(&event);
    }
}

void DrawBootCardFrame(std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal)
{
    OverlayState& ov = Ov();
    const ui::UiFrame frame = CurrentFrame();
    const ui::Canvas c(ImGui::GetForegroundDrawList(), frame, ov.fonts);
    const float f = c.Px(16.0F);
    const float pad = f * 1.5F;
    const float margin = c.Px(12.0F);
    c.Fill(frame.Window(), ui::Color(theme::kBackdropOpaque));
    const float hint_h = f * 2.4F;
    const float card_w = std::min(frame.size.x - (margin * 2.0F),
                                  std::clamp(frame.size.x * 0.72F, c.Px(340.0F), c.Px(580.0F)));
    const float inner = card_w - (pad * 2.0F);
    auto lines = WrapLines(c, message, f, inner);
    const std::vector<BootButton> buttons = BootButtons(is_fatal);
    const float btn_h = f * 2.4F;
    std::vector<ui::Rect> btn_rects;
    float bx = 0.0F;
    float by = 0.0F;
    for (const BootButton& b : buttons)
    {
        const float w = std::min(inner, c.Measure(b.label, f, true).x + (f * 1.8F));
        if (bx > 0.0F && bx + w > inner)
        {
            bx = 0.0F;
            by += btn_h + (f * 0.5F);
        }
        btn_rects.push_back({bx, by, bx + w, by + btn_h});
        bx += w + (f * 0.6F);
    }
    const float btn_block = by + btn_h;
    const float head_h = (f * 1.9F) + (subtitle.empty() ? 0.0F : f * 1.3F);
    const float avail_h =
        frame.size.y - hint_h - (margin * 2.0F) - (pad * 2.0F) - head_h - btn_block - f;
    const auto max_lines = static_cast<std::size_t>(std::max(1.0F, avail_h / (f * 1.35F)));
    if (lines.size() > max_lines)
    {
        lines.resize(max_lines);
    }
    const float card_h =
        (pad * 2.0F) + head_h + (static_cast<float>(lines.size()) * f * 1.35F) + f + btn_block;
    const float top = std::max(margin, (frame.size.y - hint_h - card_h) * 0.5F);
    const ui::Rect card{(frame.size.x - card_w) * 0.5F, top, (frame.size.x + card_w) * 0.5F,
                        top + card_h};
    c.Fill(card, ui::Color(theme::kCard), f * 0.6F);
    c.Fill(ui::Rect{card.x0, card.y0, card.x1, card.y0 + c.Px(3.0F)},
           ui::Color(is_fatal ? theme::kDanger : theme::kAccent));
    c.Border(card, ui::Color(theme::kBorder), 1.0F, f * 0.6F);
    c.Note(ui::ProbeKind::Region, "boot", card);
    float y = card.y0 + pad;
    c.Text(ImVec2(card.x0 + pad, y), f * 1.5F, ui::Color(theme::kTextPrimary),
           c.Fit(heading, f * 1.5F, inner, true), true);
    y += f * 1.9F;
    if (!subtitle.empty())
    {
        c.Text(ImVec2(card.x0 + pad, y), f * 0.9F, ui::Color(theme::kTextSecondary),
               c.Fit(subtitle, f * 0.9F, inner));
        y += f * 1.3F;
    }
    for (const std::string& l : lines)
    {
        c.Text(ImVec2(card.x0 + pad, y), f, ui::Color(theme::kTextPrimary), l);
        c.Note(ui::ProbeKind::Label, "boot-line",
               ui::Rect{card.x0 + pad, y, card.x0 + pad + c.Measure(l, f).x, y + f * 1.2F});
        y += f * 1.35F;
    }
    y += f;
    const ImGuiIO& io = ImGui::GetIO();
    for (std::size_t i = 0; i < buttons.size(); ++i)
    {
        const ui::Rect r{card.x0 + pad + btn_rects[i].x0, y + btn_rects[i].y0,
                         card.x0 + pad + btn_rects[i].x1, y + btn_rects[i].y1};
        const bool hot = r.Contains(io.MousePos);
        c.Fill(r, ui::Color(hot ? theme::kCardActive : theme::kCardHover), f * 0.4F);
        c.Border(r, ui::Color(i == 0 ? theme::kAccent : theme::kBorder), 1.0F, f * 0.4F);
        const ImVec2 t = c.Measure(buttons[i].label, f, true);
        c.Text(ImVec2(r.x0 + ((r.W() - t.x) * 0.5F), r.y0 + ((r.H() - t.y) * 0.5F)), f,
               ui::Color(theme::kTextPrimary), buttons[i].label, true);
        c.Note(ui::ProbeKind::Label, buttons[i].label,
               ui::Rect{r.x0 + ((r.W() - t.x) * 0.5F), r.y0 + ((r.H() - t.y) * 0.5F),
                        r.x0 + ((r.W() + t.x) * 0.5F), r.y1 - ((r.H() - t.y) * 0.5F)});
        if (hot && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            buttons[i].run();
        }
    }
    const ui::Rect hints{margin, frame.size.y - margin - hint_h, frame.size.x - margin,
                         frame.size.y - margin};
    ui::DrawHints(c, hints, f * 0.9F,
                  is_fatal ? std::span<const ui::HintSpec>(ui::kFatalHints)
                           : std::span<const ui::HintSpec>(ui::kPickerHints),
                  ov.bindings, ActiveDevice());
    c.Note(ui::ProbeKind::Region, "boot-footer", hints);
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
