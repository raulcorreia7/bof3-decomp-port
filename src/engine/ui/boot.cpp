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
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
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
constexpr int kStickNavThreshold = 12000;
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

void TogglePathInput()
{
    OverlayState& ov = overlay_detail::Ov();
    ov.boot.editing_path = !ov.boot.editing_path;
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(ov.boot.editing_path);
    }
}

void SubmitBootPath()
{
    OverlayState& ov = overlay_detail::Ov();
    if (ov.boot.path_input.empty())
    {
        return;
    }
    const std::scoped_lock lock(ov.boot.dialog_mutex);
    ov.boot.pending_path = ov.boot.path_input;
}

void Dismiss()
{
    OverlayState& ov = overlay_detail::Ov();
    ov.boot.editing_path = false;
    if (ov.active_backend != nullptr)
    {
        ov.active_backend->SetTextInputActive(false);
    }
    ov.boot.dismissed = true;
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
        return {{"Choose Disc Image", PickDisc},
                {"Choose Folder", PickFolder},
                {"Enter Path", TogglePathInput},
                {"Exit", Dismiss}};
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

void HandleBootKeyDown(const SDL_KeyboardEvent& key_ev, bool picker)
{
    OverlayState& ov = overlay_detail::Ov();
    if (ov.boot.editing_path)
    {
        if (key_ev.key == SDLK_V && (key_ev.mod & SDL_KMOD_CTRL) != 0U)
        {
            PasteClipboardToBootPath(ov);
        }
        return;
    }
    if (key_ev.key == SDLK_ESCAPE)
    {
        Dismiss();
    }
    else if (picker && key_ev.key == SDLK_F)
    {
        PickFolder();
    }
}

bool WindowlessVideoDriver()
{
    const char* driver = core::GetEnv(SDL_HINT_VIDEO_DRIVER);
    return driver != nullptr &&
           (std::string_view(driver) == "offscreen" || std::string_view(driver) == "dummy");
}

ui::NavMask PollBootKeyboardNav()
{
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    auto down = [&](SDL_Scancode sc)
    { return keys != nullptr && static_cast<int>(sc) < count && keys[sc]; };
    ui::NavMask held = 0U;
    if (down(SDL_SCANCODE_LEFT) || down(SDL_SCANCODE_A))
    {
        held |= ui::Bit(ui::NavKey::Left);
    }
    if (down(SDL_SCANCODE_RIGHT) || down(SDL_SCANCODE_D))
    {
        held |= ui::Bit(ui::NavKey::Right);
    }
    if (down(SDL_SCANCODE_RETURN) || down(SDL_SCANCODE_SPACE))
    {
        held |= ui::Bit(ui::NavKey::Confirm);
    }
    if (down(SDL_SCANCODE_ESCAPE) || down(SDL_SCANCODE_BACKSPACE))
    {
        held |= ui::Bit(ui::NavKey::Back);
    }
    return held;
}

ui::NavMask ReadGamepadBootNav(SDL_Gamepad* gp)
{
    ui::NavMask held = 0U;
    const int lx = SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTX);
    if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || lx < -kStickNavThreshold)
    {
        held |= ui::Bit(ui::NavKey::Left);
    }
    if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || lx > kStickNavThreshold)
    {
        held |= ui::Bit(ui::NavKey::Right);
    }
    if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_SOUTH))
    {
        held |= ui::Bit(ui::NavKey::Confirm);
    }
    if (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_EAST))
    {
        held |= ui::Bit(ui::NavKey::Back);
    }
    return held;
}

ui::NavMask PollBootGamepadNav(bool& saw_pad)
{
    int n = 0;
    const core::UniqueHandle<SDL_JoystickID, SDLFreeDeleter> ids(SDL_GetGamepads(&n));
    ui::NavMask held = 0U;
    for (int i = 0; ids && i < n; ++i)
    {
        SDL_Gamepad* gp = SDL_GetGamepadFromID(ids.get()[i]);
        const bool opened_here = gp == nullptr;
        if (opened_here)
        {
            gp = SDL_OpenGamepad(ids.get()[i]);
        }
        if (gp == nullptr)
        {
            continue;
        }
        held |= ReadGamepadBootNav(gp);
        if (opened_here)
        {
            SDL_CloseGamepad(gp);
        }
    }
    saw_pad = held != 0U;
    return held;
}

void StepBootLoopNav(OverlayState& ov)
{
    if (ov.boot.editing_path)
    {
        ov.nav_fired = 0U;
        return;
    }
    bool saw_pad = false;
    const ui::NavMask held = PollBootKeyboardNav() | PollBootGamepadNav(saw_pad);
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
        ov.boot.editing_path = false;
        ov.active_backend->SetTextInputActive(false);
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
    if (ev.enter)
    {
        SubmitBootPath();
    }
}

float DrawBootPathBox(const ui::Canvas& c, const OverlayState& ov, float x0, float y0, float inner,
                      float f, const theme::UiTheme& ui_theme)
{
    if (!ov.boot.editing_path)
    {
        return y0;
    }
    const float box_h = f * kPathInputHeightEm;
    const ui::Rect box{x0, y0, x0 + inner, y0 + box_h};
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

void InitBootPickerState(OverlayState& ov, const Game& game, std::string_view message,
                         const DiscCheck& check)
{
    ov.boot_phase = BootPhase::Picker;
    ov.boot.title = game.title;
    ov.boot.subtitle = std::format("{} ({})", game.region, game.serial);
    ov.boot.message =
        message.empty()
            ? std::format("Select your {} ({}, {}) disc image (.cue/.bin/.iso) or extracted "
                          "folder to begin.\nChoose a file below, drag and drop it onto this "
                          "window, or enter a path.",
                          game.title, game.region, game.serial)
            : std::string(message);
    ov.boot.log_path.clear();
    ov.boot.check = &check;
    ov.boot.focused_btn = 0;
    ov.boot.editing_path = false;
    ov.boot.path_input.clear();
    ov.boot.accepted = false;
    ov.boot.dismissed = false;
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
        HandleBootKeyDown(event.key, ov.boot_phase == BootPhase::Picker);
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
    StepBootPathTextInput(ov);
    StepBootButtonNav(ov, buttons);
    const BootButtonLayout btn_layout = LayoutBootButtons(c, buttons, f, inner);
    const float path_h = ov.boot.editing_path ? (f * (kPathInputHeightEm + kPathInputGapEm)) : 0.0F;
    const float head_h = (f * kHeadingStepEm) + (subtitle.empty() ? 0.0F : f * kSubtitleStepEm);
    const ui::Rect card = LayoutBootCardRect(frame, margin, hint_h, pad, f, card_w, head_h, path_h,
                                             btn_layout.height, lines);
    const theme::UiTheme ui_theme = ActiveTheme();
    ui::DrawThemedPanel(c, card, ui_theme, 1.0F, f * kCardRadiusEm);
    if (!ui_theme.HasSkin())
    {
        c.Fill(ui::Rect{card.x0, card.y0, card.x1, card.y0 + c.Px(kAccentBarPx)},
               ui::Color(is_fatal ? theme::kDanger : ui_theme.accent));
    }
    c.Note(ui::ProbeKind::Region, "boot", card);
    const float body_end = DrawBootCardText(c, card, pad, inner, f, heading, subtitle, lines);
    const float btn_y = DrawBootPathBox(c, ov, card.x0 + pad, body_end, inner, f, ui_theme);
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
    InitBootPickerState(ov, game, message, check);
    (void)SDL_InitSubSystem(SDL_INIT_GAMEPAD);

    while (!ov.boot.accepted && !ov.boot.dismissed && !psx::QuitRequested())
    {
        psx::PollHostEvents();
        StepBootLoopNav(ov);
        if (TryAcceptPendingBootDisc(ov, check))
        {
            break;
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
    ov.boot.focused_btn = 0;
    ov.boot.editing_path = false;
    ov.boot.accepted = false;
    ov.boot.dismissed = false;
    (void)SDL_InitSubSystem(SDL_INIT_GAMEPAD);

    while (!ov.boot.dismissed && !psx::QuitRequested())
    {
        psx::PollHostEvents();
        StepBootLoopNav(ov);
        psx::PresentPausedFrame();
    }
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
