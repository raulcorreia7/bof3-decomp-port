#include "core/log.h"
#include "core/math.h"
#include "core/raii.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/overlay.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/draw_backend.h"
#include "engine/ui/internal.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/widgets.h"
#include "frontend/host.h"
#include "frontend/pad_input.h"
#include "frontend/video_sdl3.h"
#include "machine/game.h"
#include "platform/platform.h"
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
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
constexpr float kPathInputHeightEm = 2.2F;
constexpr float kPathInputGapEm = 0.7F;
constexpr float kBootStickThreshold = 0.37F;
constexpr unsigned char kAsciiPrintableMin = 0x20U;

struct SDLFreeDeleter
{
    void operator()(void* ptr) const noexcept { SDL_free(ptr); }
};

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

void PickDisc(OverlayState& ov)
{
    static constexpr std::array<SDL_DialogFileFilter, 2> kFilters = {{
        {"PlayStation disc images", "cue;bin;iso;img"},
        {"All files", "*"},
    }};
    SDL_ShowOpenFileDialog(OnBootDialogResult, &ov.boot, ov.window, kFilters.data(),
                           static_cast<int>(kFilters.size()), nullptr, false);
}

void PickFolder(OverlayState& ov)
{
    SDL_ShowOpenFolderDialog(OnBootDialogResult, &ov.boot, ov.window, nullptr, false);
}

void SetPathInputActive(OverlayState& ov, bool active)
{
    ov.boot.editing_path = active;
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(active);
    }
}

void Dismiss(OverlayState& ov)
{
    SetPathInputActive(ov, false);
    ov.boot.dismissed = true;
}

struct BootButton
{
    const char* label;
    void (*run)(OverlayState&);
};

std::vector<BootButton> BootButtons(const OverlayState& ov, bool is_fatal)
{
    if (!is_fatal)
    {
        return {
            {"Choose Disc Image", PickDisc},
            {"Choose Folder", PickFolder},
            {"Enter Path", [](OverlayState& s) { SetPathInputActive(s, !s.boot.editing_path); }},
            {"Exit", Dismiss},
        };
    }
    std::vector<BootButton> out;
    if (!ov.boot.log_path.empty())
    {
        out.push_back({"Copy Log Path",
                       [](OverlayState& s) { SDL_SetClipboardText(s.boot.log_path.c_str()); }});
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
    std::string next = line.empty() ? word : (line + ' ' + word);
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
               ui::Rect{card.x0 + pad, y, card.x0 + pad + c.Measure(l, f).x,
                        y + (f * kBodyLineHeightEm)});
        y += f * kBodyLineStepEm;
    }
    return y + f;
}

void DrawBootButtons(const ui::Canvas& c, OverlayState& ov, float x0, float y0, float f,
                     std::span<const BootButton> buttons, std::span<const ui::Rect> btn_rects,
                     const theme::UiTheme& ui_theme)
{
    const ui::InputState in = c.Input();
    for (std::size_t i = 0; i < buttons.size(); ++i)
    {
        const ui::Rect r{x0 + btn_rects[i].x0, y0 + btn_rects[i].y0, x0 + btn_rects[i].x1,
                         y0 + btn_rects[i].y1};
        const bool is_sel = std::cmp_equal(i, ov.boot.focused_btn);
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
        c.Note(ui::ProbeKind::Label, buttons[i].label, ui::Rect{tx, ty, tx + t.x, ty + t.y});
        if (hot && in.mouse_left_clicked)
        {
            buttons[i].run(ov);
        }
    }
}

void PasteClipboardToBootPath(OverlayState& ov)
{
    const core::UniqueHandle<char, SDLFreeDeleter> clip(SDL_GetClipboardText());
    if (!clip)
    {
        return;
    }
    for (const char* p = clip.get(); *p != '\0'; ++p)
    {
        if (static_cast<unsigned char>(*p) >= kAsciiPrintableMin)
        {
            ov.boot.path_input.push_back(*p);
        }
    }
}

bool WindowlessVideoDriver()
{
    const char* driver = core::GetEnv(SDL_HINT_VIDEO_DRIVER);
    return driver != nullptr &&
           (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
}

ui::NavMask PollBootNav(bool& saw_pad)
{
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    const auto down = [&](SDL_Scancode sc)
    { return keys != nullptr && static_cast<int>(sc) < count && keys[sc]; };
    const auto add_key = [](ui::NavMask& dst, bool active, ui::NavKey key)
    {
        if (active)
        {
            dst = static_cast<ui::NavMask>(dst | ui::Bit(key));
        }
    };
    ui::NavMask kb = 0U;
    add_key(kb, down(SDL_SCANCODE_LEFT) || down(SDL_SCANCODE_A), ui::NavKey::Left);
    add_key(kb, down(SDL_SCANCODE_RIGHT) || down(SDL_SCANCODE_D), ui::NavKey::Right);
    add_key(kb, down(SDL_SCANCODE_RETURN) || down(SDL_SCANCODE_SPACE), ui::NavKey::Confirm);
    add_key(kb, down(SDL_SCANCODE_ESCAPE) || down(SDL_SCANCODE_BACKSPACE), ui::NavKey::Back);

    const PadDeviceState snap = frontend::SampleAnyGamepad();
    const auto btn = [&snap](PadToken t) { return snap.buttons[static_cast<std::size_t>(t)]; };
    ui::NavMask pad = 0U;
    add_key(pad, btn(PadToken::DpadLeft) || snap.left_x < -kBootStickThreshold, ui::NavKey::Left);
    add_key(pad, btn(PadToken::DpadRight) || snap.left_x > kBootStickThreshold, ui::NavKey::Right);
    add_key(pad, btn(PadToken::South), ui::NavKey::Confirm);
    add_key(pad, btn(PadToken::East), ui::NavKey::Back);
    saw_pad = pad != 0U;
    return static_cast<ui::NavMask>(kb | pad);
}

void StepBootLoopNav(OverlayState& ov)
{
    if (ov.boot.editing_path)
    {
        ov.nav_fired = 0U;
        return;
    }
    bool saw_pad = false;
    const ui::NavMask held = PollBootNav(saw_pad);
    if (saw_pad)
    {
        ov.last_input_gamepad = true;
    }
    const std::uint64_t now_ns = SDL_GetTicksNS();
    constexpr float kMaxBootDt = 0.1F;
    const float dt = ov.last_tick_ns == 0U ? 0.0F
                                           : std::min(static_cast<float>(now_ns - ov.last_tick_ns) /
                                                          static_cast<float>(SDL_NS_PER_SECOND),
                                                      kMaxBootDt);
    ov.last_tick_ns = now_ns;
    ov.nav_fired = ov.nav.Update(held, dt);
}

void StepBootPathTextInput(OverlayState& ov)
{
    if (!ov.boot.editing_path || ov.active_backend == nullptr)
    {
        return;
    }
    const ui::TextInputEvent ev = ov.active_backend->ConsumeTextInput();
    if (ev.escape)
    {
        SetPathInputActive(ov, false);
        return;
    }
    if (ev.backspace && !ov.boot.path_input.empty())
    {
        ov.boot.path_input.pop_back();
    }
    for (const char ch : ev.text)
    {
        if (static_cast<unsigned char>(ch) >= kAsciiPrintableMin)
        {
            ov.boot.path_input.push_back(ch);
        }
    }
    if (ev.enter && !ov.boot.path_input.empty())
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        ov.boot.pending_path = ov.boot.path_input;
    }
}

float DrawBootPathBox(const ui::Canvas& c, const OverlayState& ov, float x0, float y0, float inner,
                      float f, const theme::UiTheme& ui_theme)
{
    if (!ov.boot.editing_path)
    {
        return y0;
    }
    const ui::Rect box{x0, y0, x0 + inner, y0 + (f * kPathInputHeightEm)};
    c.Fill(box, ui::Color(ui_theme.card), f * kButtonRadiusEm);
    c.Border(box, ui::Color(ui_theme.accent), 1.0F, f * kButtonRadiusEm);
    const std::string display = ov.boot.path_input.empty()
                                    ? "Type or Ctrl+V path to .cue/.bin/.iso, Enter to load..."
                                    : (ov.boot.path_input + "_");
    const ui::Color32 col =
        ui::Color(ov.boot.path_input.empty() ? ui_theme.text_muted : ui_theme.text_primary);
    const float ty = box.y0 + ((box.H() - c.Measure(display, f).y) * kHalf);
    c.Text(ui::Vec2(box.x0 + (f * kHalf), ty), f, col, c.Fit(display, f, inner - f));
    c.Note(ui::ProbeKind::Region, "boot-path", box);
    return box.y1 + (f * kPathInputGapEm);
}

ui::Rect LayoutBootCardRect(const ui::UiFrame& frame, float margin, float hint_h, float pad,
                            float f, float card_w, float head_h, float path_h, float btn_h,
                            std::vector<std::string>& lines)
{
    const float avail_h =
        frame.size.y - hint_h - (margin * kDouble) - (pad * kDouble) - head_h - path_h - btn_h - f;
    const auto max_lines =
        static_cast<std::size_t>(std::max(1.0F, avail_h / (f * kBodyLineStepEm)));
    if (lines.size() > max_lines)
    {
        lines.resize(max_lines);
    }
    const float card_h = (pad * kDouble) + head_h +
                         (static_cast<float>(lines.size()) * f * kBodyLineStepEm) + f + path_h +
                         btn_h;
    const float top = std::max(margin, (frame.size.y - hint_h - card_h) * kHalf);
    return {(frame.size.x - card_w) * kHalf, top, (frame.size.x + card_w) * kHalf, top + card_h};
}

bool TryAcceptPendingBootDisc(OverlayState& ov, const DiscCheck& check)
{
    std::filesystem::path candidate;
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        candidate = std::exchange(ov.boot.pending_path, {});
    }
    if (candidate.empty() || !check)
    {
        return false;
    }
    const std::string err = check(candidate);
    if (err.empty())
    {
        ov.boot.accepted = true;
        return true;
    }
    ov.boot.message = err;
    return false;
}

bool RunBootModal(const machine::Game& game, BootPhase phase, std::string title,
                  std::string message, std::string log_path, const DiscCheck* check)
{
    frontend::SetHeadlessMode(false);
    const std::string win_title(game.title);
    frontend::SetWindowTitle(win_title.c_str());
    OverlayController controller;
    OverlayConfig cfg{};
    cfg.game = &game;
    controller.Install(cfg);
    OverlayState& ov = controller.State();
    auto reset_phase = core::MakeScopeExit([&ov] { ov.boot_phase = BootPhase::Running; });
    ov.boot_phase = phase;
    ov.boot.title = std::move(title);
    ov.boot.subtitle = std::format("{} ({})", game.region, game.serial);
    ov.boot.message = std::move(message);
    ov.boot.log_path = std::move(log_path);
    ov.boot.check = check;
    ov.boot.focused_btn = 0;
    ov.boot.editing_path = false;
    ov.boot.path_input.clear();
    ov.boot.accepted = false;
    ov.boot.dismissed = false;
    (void)SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    while (!ov.boot.accepted && !ov.boot.dismissed && !frontend::QuitRequested())
    {
        frontend::PollHostEvents();
        StepBootLoopNav(ov);
        if (check != nullptr && TryAcceptPendingBootDisc(ov, *check))
        {
            break;
        }
        frontend::PresentPausedFrame();
    }
    return ov.boot.accepted;
}

void HandleBootKeyDown(OverlayState& ov, const SDL_KeyboardEvent& key)
{
    if (ov.boot.editing_path)
    {
        if (key.key == SDLK_V && (key.mod & SDL_KMOD_CTRL) != 0U)
        {
            PasteClipboardToBootPath(ov);
        }
        return;
    }
    if (key.key == SDLK_ESCAPE)
    {
        Dismiss(ov);
    }
    else if (ov.boot_phase == BootPhase::Picker && key.key == SDLK_F)
    {
        PickFolder(ov);
    }
}

void StepBootButtonNav(OverlayState& ov, std::span<const BootButton> buttons)
{
    if (buttons.empty())
    {
        return;
    }
    const int max_b = static_cast<int>(buttons.size()) - 1;
    ov.boot.focused_btn = core::Clamp(ov.boot.focused_btn, 0, max_b);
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
        buttons[static_cast<std::size_t>(ov.boot.focused_btn)].run(ov);
    }
    else if ((ov.nav_fired & ui::Bit(ui::NavKey::Back)) != 0U)
    {
        Dismiss(ov);
    }
}

}

namespace overlay_detail
{

void HandleBootSDLEvent(OverlayState& ov, const SDL_Event& event)
{
    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data != nullptr &&
        ov.boot_phase == BootPhase::Picker)
    {
        const std::scoped_lock lock(ov.boot.dialog_mutex);
        ov.boot.pending_path = event.drop.data;
    }
    else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
    {
        HandleBootKeyDown(ov, event.key);
    }
    if (ov.gpu_ready && ov.active_backend != nullptr)
    {
        ov.active_backend->ProcessEvent(event);
    }
}

void DrawBootCardFrame(OverlayState& ov, std::string_view heading, std::string_view subtitle,
                       std::string_view message, bool is_fatal)
{
    if (ov.active_backend == nullptr)
    {
        return;
    }
    const ui::UiFrame frame = CurrentFrame(ov);
    const ui::Canvas c(ov.active_backend, frame);
    const float f = c.Px(kFontPx);
    const float pad = f * kPadEm;
    const float margin = c.Px(kMarginPx);
    c.Fill(frame.Window(), ui::Color(theme::kBackdropOpaque));
    const float hint_h = f * kHintHeightEm;
    const float card_w = std::min(
        frame.size.x - (margin * kDouble),
        core::Clamp(frame.size.x * kCardWidthFrac, c.Px(kCardMinWidthPx), c.Px(kCardMaxWidthPx)));
    const float inner = card_w - (pad * kDouble);
    auto lines = WrapLines(c, message, f, inner);
    const std::vector<BootButton> buttons = BootButtons(ov, is_fatal);
    StepBootPathTextInput(ov);
    StepBootButtonNav(ov, buttons);
    const BootButtonLayout btn_layout = LayoutBootButtons(c, buttons, f, inner);
    const float path_h = ov.boot.editing_path ? (f * (kPathInputHeightEm + kPathInputGapEm)) : 0.0F;
    const float head_h = (f * kHeadingStepEm) + (subtitle.empty() ? 0.0F : f * kSubtitleStepEm);
    const ui::Rect card = LayoutBootCardRect(frame, margin, hint_h, pad, f, card_w, head_h, path_h,
                                             btn_layout.height, lines);
    const theme::UiTheme ui_theme = ActiveTheme(ov);
    ui::DrawThemedPanel(c, card, ui_theme, 1.0F, f * kCardRadiusEm);
    if (!ui_theme.HasSkin())
    {
        c.Fill(ui::Rect{card.x0, card.y0, card.x1, card.y0 + c.Px(kAccentBarPx)},
               ui::Color(is_fatal ? theme::kDanger : ui_theme.accent));
    }
    c.Note(ui::ProbeKind::Region, "boot", card);
    const float body_end = DrawBootCardText(c, card, pad, inner, f, heading, subtitle, lines);
    const float btn_y = DrawBootPathBox(c, ov, card.x0 + pad, body_end, inner, f, ui_theme);
    DrawBootButtons(c, ov, card.x0 + pad, btn_y, f, buttons, btn_layout.rects, ui_theme);
    const ui::Rect hints{margin, frame.size.y - margin - hint_h, frame.size.x - margin,
                         frame.size.y - margin};
    const std::span<const ui::HintSpec> spec =
        is_fatal ? std::span<const ui::HintSpec>(ui::kFatalHints)
                 : std::span<const ui::HintSpec>(ui::kPickerHints);
    ui::DrawHints(c, hints, f * kFooterHintFontEm, spec, ov.bindings, ActiveDevice(ov));
    c.Note(ui::ProbeKind::Region, "boot-footer", hints);
}

}

bool RunBootDiscPicker(const machine::Game& game, std::string_view message, const DiscCheck& check)
{
    const std::string body =
        message.empty()
            ? std::format("Select your {} ({}, {}) disc image (.cue/.bin/.iso) or extracted "
                          "folder to begin.\nChoose a file below, drag and drop it onto this "
                          "window, or enter a path.",
                          game.title, game.region, game.serial)
            : std::string(message);
    return RunBootModal(game, BootPhase::Picker, std::string(game.title), body, {}, &check);
}

void RunBootFatal(const machine::Game& game, std::string_view sentence,
                  const std::filesystem::path& log_path)
{
    (void)RunBootModal(game, BootPhase::Fatal, std::format("{} cannot start", game.title),
                       std::string(sentence), log_path.string(), nullptr);
}

std::string WrongDiscSentence(const std::optional<std::string>& found, const machine::Game& game,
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
    return frontend::ExecutableDir();
}

bool IsPortableMode()
{
    constexpr std::string_view kPortableMarker = "portable.txt";
    std::error_code ec;
    const std::filesystem::path exe_dir = frontend::ExecutableDir();
    return !exe_dir.empty() && std::filesystem::exists(exe_dir / kPortableMarker, ec);
}

std::filesystem::path SettingsDir(std::string_view config_name)
{
    return frontend::ResolveConfigDir(config_name);
}

bool AskForDisc(const machine::Game& game, std::string_view message, const DiscCheck& check,
                [[maybe_unused]] const std::filesystem::path& settings_file,
                [[maybe_unused]] Settings* settings)
{
    return !WindowlessVideoDriver() && RunBootDiscPicker(game, message, check);
}

void ShowFatal(const machine::Game& game, std::string_view sentence)
{
    const auto log = core::Log::Path();
    if (!WindowlessVideoDriver() && std::string_view(frontend::GetGpuDriverName()) != "none")
    {
        RunBootFatal(game, sentence, log);
        return;
    }
    std::string text(sentence);
    if (!log.empty())
    {
        text += "\n\nDetails are in " + log.string();
    }
    frontend::ShowHostErrorDialog(game.title, text);
}

}
