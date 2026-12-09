#include "core/log.h"
#include "core/raii.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/internal.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/widgets.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "platform/platform.h"
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_stdinc.h>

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

constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kFontPx = 16.0F;
constexpr float kPadEm = 1.5F;
constexpr float kMarginPx = 12.0F;
constexpr float kHintHeightEm = 2.4F;
constexpr float kCardWidthFrac = 0.72F;
constexpr float kCardMinWidthPx = 340.0F;
constexpr float kCardMaxWidthPx = 580.0F;
constexpr float kButtonHeightEm = 2.4F;
constexpr float kButtonPadXEm = 1.8F;
constexpr float kButtonRowGapEm = 0.5F;
constexpr float kButtonColGapEm = 0.6F;
constexpr float kHeadingFontEm = 1.5F;
constexpr float kHeadingStepEm = 1.9F;
constexpr float kSubtitleFontEm = 0.9F;
constexpr float kSubtitleStepEm = 1.3F;
constexpr float kBodyLineHeightEm = 1.2F;
constexpr float kBodyLineStepEm = 1.35F;
constexpr float kCardRadiusEm = 0.6F;
constexpr float kAccentBarPx = 3.0F;
constexpr float kButtonRadiusEm = 0.4F;
constexpr float kFooterHintFontEm = 0.9F;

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
    static constexpr std::array<SDL_DialogFileFilter, 2> kFilters = {
        {
            {"PlayStation disc images", "cue;bin;iso;img"},
            {"All files", "*"},
        },
    };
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

void FlushWrappedWord(const ui::Canvas& c, float size, float max_w, std::vector<std::string>& lines,
                      std::string& line, std::string& word)
{
    if (word.empty())
    {
        return;
    }
    std::string next = line;
    if (!next.empty())
    {
        next += ' ';
    }
    next += word;
    if (!line.empty() && c.Measure(next, size).x > max_w)
    {
        lines.push_back(std::move(line));
        line = std::move(word);
    }
    else
    {
        line = std::move(next);
    }
    word.clear();
}

std::vector<std::string> WrapLines(const ui::Canvas& c, std::string_view text, float size,
                                   float max_w)
{
    std::vector<std::string> lines;
    std::string line;
    std::string word;
    for (const char ch : text)
    {
        if (ch == ' ' || ch == '\n')
        {
            FlushWrappedWord(c, size, max_w, lines, line, word);
            if (ch == '\n')
            {
                lines.push_back(std::move(line));
                line.clear();
            }
            continue;
        }
        word += ch;
    }
    FlushWrappedWord(c, size, max_w, lines, line, word);
    if (!line.empty())
    {
        lines.push_back(std::move(line));
    }
    for (std::string& l : lines)
    {
        l = c.Fit(l, size, max_w);
    }
    return lines;
}

struct BootButtonLayout
{
    std::vector<ui::Rect> rects;
    float height = 0.0F;
};

BootButtonLayout LayoutBootButtons(const ui::Canvas& c, std::span<const BootButton> buttons,
                                   float f, float inner)
{
    const float btn_h = f * kButtonHeightEm;
    BootButtonLayout out;
    float bx = 0.0F;
    float by = 0.0F;
    for (const BootButton& b : buttons)
    {
        const float w = std::min(inner, c.Measure(b.label, f, true).x + (f * kButtonPadXEm));
        if (bx > 0.0F && bx + w > inner)
        {
            bx = 0.0F;
            by += btn_h + (f * kButtonRowGapEm);
        }
        out.rects.push_back({bx, by, bx + w, by + btn_h});
        bx += w + (f * kButtonColGapEm);
    }
    out.height = by + btn_h;
    return out;
}

float DrawBootCardText(const ui::Canvas& c, const ui::Rect& card, float pad, float inner, float f,
                       std::string_view heading, std::string_view subtitle,
                       std::span<const std::string> lines)
{
    float y = card.y0 + pad;
    c.Text(ui::Vec2(card.x0 + pad, y), f * kHeadingFontEm, ui::Color(theme::kTextPrimary),
           c.Fit(heading, f * kHeadingFontEm, inner, true), true);
    y += f * kHeadingStepEm;
    if (!subtitle.empty())
    {
        c.Text(ui::Vec2(card.x0 + pad, y), f * kSubtitleFontEm, ui::Color(theme::kTextSecondary),
               c.Fit(subtitle, f * kSubtitleFontEm, inner));
        y += f * kSubtitleStepEm;
    }
    for (const std::string& l : lines)
    {
        c.Text(ui::Vec2(card.x0 + pad, y), f, ui::Color(theme::kTextPrimary), l);
        c.Note(ui::ProbeKind::Label, "boot-line",
               ui::Rect{
                   card.x0 + pad,
                   y,
                   card.x0 + pad + c.Measure(l, f).x,
                   y + (f * kBodyLineHeightEm),
               });
        y += f * kBodyLineStepEm;
    }
    return y + f;
}

void DrawBootButtons(const ui::Canvas& c, float x0, float y0, float f,
                     std::span<const BootButton> buttons, std::span<const ui::Rect> btn_rects,
                     int focused, const theme::UiTheme& ui_theme)
{
    const ui::InputState in = c.Input();
    for (std::size_t i = 0; i < buttons.size(); ++i)
    {
        const ui::Rect r{
            x0 + btn_rects[i].x0,
            y0 + btn_rects[i].y0,
            x0 + btn_rects[i].x1,
            y0 + btn_rects[i].y1,
        };
        const bool is_sel = std::cmp_equal(i, focused);
        const bool hot = r.Contains(in.mouse_pos);
        c.Fill(r, ui::Color(hot || is_sel ? ui_theme.card_active : ui_theme.card),
               f * kButtonRadiusEm);
        if (is_sel)
        {
            ui::DrawFocusFrame(c, r, ui_theme, 1.0F, f * kButtonRadiusEm, true);
            c.Note(ui::ProbeKind::Region, "focus", r);
        }
        else
        {
            c.Border(r, ui::Color(ui_theme.border), 1.0F, f * kButtonRadiusEm);
        }
        const ui::Vec2 t = c.Measure(buttons[i].label, f, true);
        const float tx = r.x0 + ((r.W() - t.x) * kHalf);
        const float ty = r.y0 + ((r.H() - t.y) * kHalf);
        c.Text(ui::Vec2(tx, ty), f, ui::Color(ui_theme.text_primary), buttons[i].label, true);
        c.Note(ui::ProbeKind::Label, buttons[i].label,
               ui::Rect{
                   tx,
                   ty,
                   r.x0 + ((r.W() + t.x) * kHalf),
                   r.y1 - ((r.H() - t.y) * kHalf),
               });
        if (hot && in.mouse_left_clicked)
        {
            buttons[i].run();
        }
    }
}

void DrawBootFooter(const ui::Canvas& c, const ui::UiFrame& frame, float margin, float hint_h,
                    float f, bool is_fatal, const OverlayState& ov)
{
    const ui::Rect hints{
        margin,
        frame.size.y - margin - hint_h,
        frame.size.x - margin,
        frame.size.y - margin,
    };
    const std::span<const ui::HintSpec> spec =
        is_fatal ? std::span<const ui::HintSpec>(ui::kFatalHints)
                 : std::span<const ui::HintSpec>(ui::kPickerHints);
    ui::DrawHints(c, hints, f * kFooterHintFontEm, spec, ov.bindings,
                  overlay_detail::ActiveDevice());
    c.Note(ui::ProbeKind::Region, "boot-footer", hints);
}

void HandleBootKeyDown(SDL_Keycode key, bool picker)
{
    if (key == SDLK_ESCAPE)
    {
        Dismiss();
        return;
    }
    if (!picker)
    {
        if (key == SDLK_RETURN)
        {
            Dismiss();
        }
        return;
    }
    if (key == SDLK_RETURN)
    {
        PickDisc();
    }
    else if (key == SDLK_F)
    {
        PickFolder();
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
    const char* driver = core::GetEnv("SDL_VIDEO_DRIVER");
    return driver != nullptr &&
           (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
}

}

namespace overlay_detail
{

void HandleBootSDLEvent(const SDL_Event& event)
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
        HandleBootKeyDown(event.key.key, ov.boot_phase == BootPhase::Picker);
    }
    if (ov.gpu_ready && ov.active_backend != nullptr)
    {
        ov.active_backend->ProcessEvent(event);
    }
}

void StepBootButtonNav(OverlayState& ov, const std::vector<BootButton>& buttons)
{
    if (buttons.empty())
    {
        return;
    }
    const int max_b = static_cast<int>(buttons.size()) - 1;
    ov.boot.focused_btn = std::clamp(ov.boot.focused_btn, 0, max_b);
    if ((ov.nav_fired & ui::Bit(ui::NavKey::Left)) != 0U)
    {
        ov.boot.focused_btn = std::max(0, ov.boot.focused_btn - 1);
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::Right)) != 0U)
    {
        ov.boot.focused_btn = std::min(max_b, ov.boot.focused_btn + 1);
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::Confirm)) != 0U)
    {
        buttons[static_cast<std::size_t>(ov.boot.focused_btn)].run();
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::Back)) != 0U)
    {
        Dismiss();
    }
}

void DrawBootCardFrame(std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal)
{
    OverlayState& ov = Ov();
    if (ov.active_backend == nullptr)
    {
        return;
    }
    const ui::UiFrame frame = CurrentFrame();
    const ui::Canvas c(ov.active_backend, frame);
    const float f = c.Px(kFontPx);
    const float pad = f * kPadEm;
    const float margin = c.Px(kMarginPx);
    c.Fill(frame.Window(), ui::Color(theme::kBackdropOpaque));
    const float hint_h = f * kHintHeightEm;
    const float card_w = std::min(
        frame.size.x - (margin * kDouble),
        std::clamp(frame.size.x * kCardWidthFrac, c.Px(kCardMinWidthPx), c.Px(kCardMaxWidthPx)));
    const float inner = card_w - (pad * kDouble);
    auto lines = WrapLines(c, message, f, inner);
    const std::vector<BootButton> buttons = BootButtons(is_fatal);
    StepBootButtonNav(ov, buttons);
    const BootButtonLayout btn_layout = LayoutBootButtons(c, buttons, f, inner);
    const float head_h = (f * kHeadingStepEm) + (subtitle.empty() ? 0.0F : f * kSubtitleStepEm);
    const float avail_h = frame.size.y - hint_h - (margin * kDouble) - (pad * kDouble) - head_h -
                          btn_layout.height - f;
    const auto max_lines =
        static_cast<std::size_t>(std::max(1.0F, avail_h / (f * kBodyLineStepEm)));
    if (lines.size() > max_lines)
    {
        lines.resize(max_lines);
    }
    const float card_h = (pad * kDouble) + head_h +
                         (static_cast<float>(lines.size()) * f * kBodyLineStepEm) + f +
                         btn_layout.height;
    const float top = std::max(margin, (frame.size.y - hint_h - card_h) * kHalf);
    const ui::Rect card{(frame.size.x - card_w) * kHalf, top, (frame.size.x + card_w) * kHalf,
                        top + card_h};
    const theme::UiTheme ui_theme = ActiveTheme();
    ui::DrawThemedPanel(c, card, ui_theme, 1.0F, f * kCardRadiusEm);
    if (!ui_theme.HasSkin())
    {
        c.Fill(ui::Rect{card.x0, card.y0, card.x1, card.y0 + c.Px(kAccentBarPx)},
               ui::Color(is_fatal ? theme::kDanger : ui_theme.accent));
    }
    c.Note(ui::ProbeKind::Region, "boot", card);
    const float btn_y = DrawBootCardText(c, card, pad, inner, f, heading, subtitle, lines);
    DrawBootButtons(c, card.x0 + pad, btn_y, f, buttons, btn_layout.rects, ov.boot.focused_btn,
                    ui_theme);
    DrawBootFooter(c, frame, margin, hint_h, f, is_fatal, ov);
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
    auto reset_phase = core::MakeScopeExit([&ov] { ov.boot_phase = BootPhase::Running; });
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
    auto reset_phase = core::MakeScopeExit([&ov] { ov.boot_phase = BootPhase::Running; });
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
    struct SDLFreeDeleter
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
    const core::UniqueHandle<char, SDLFreeDeleter> pref(SDL_GetPrefPath("", pref_app.c_str()));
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
