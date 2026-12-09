#include "engine/ui/console.h"

#include "core/log.h"
#include "core/strings.h"
#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/settings_table.h"
#include "engine/ui/backend.h"
#include "engine/ui/canvas.h"
#include "engine/ui/internal.h"
#include "engine/ui/prompts.h"
#include "engine/ui/theme.h"
#include "engine/ui/widgets.h"
#include "machine/ui_skin.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::ui
{
namespace
{
constexpr float kFontPx = 14.0F;
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kMarginPx = 14.0F;
constexpr float kPadPx = 12.0F;
constexpr float kRadiusFrac = 0.4F;
constexpr float kConsoleHeightFrac = 0.62F;
constexpr float kLineStepFrac = 1.35F;
constexpr float kInputHeightFrac = 2.0F;
constexpr float kQuickBarHeightFrac = 1.9F;
constexpr float kHeaderHeightFrac = 1.8F;
constexpr float kFooterHeightFrac = 1.5F;
constexpr float kScrimAlpha = 0.55F;
constexpr float kPanelAlpha = 0.96F;
constexpr float kGameQuickGapPx = 4.0F;
constexpr float kGameQuickPadPx = 6.0F;
constexpr float kGameGlyphBaseH = 12.0F;
constexpr std::size_t kLogTailBytes = 8192U;
constexpr std::size_t kMaxOutputLines = 64U;
constexpr std::size_t kQuickCmdCount = 7U;
constexpr int kDecimalBase = 10;

constexpr std::array<const char*, kQuickCmdCount> kQuickCmds = {
    "help", "status", "style", "hud", "vram", "clear", "close",
};

constexpr std::array<HintSpec, 4> kConsoleHints = {{
    {"Run", {NavKey::Confirm, NavKey::Count}},
    {"Close", {NavKey::Back, NavKey::Count}},
    {"Scroll", {NavKey::Up, NavKey::Down}},
    {"Quick Cmd", {NavKey::Left, NavKey::Right}},
}};

void PushOutput(ConsoleState& st, std::string line)
{
    st.output.push_back(std::move(line));
    if (st.output.size() > kMaxOutputLines)
    {
        st.output.erase(st.output.begin());
    }
}

std::vector<std::string> SplitArgs(std::string_view line)
{
    std::vector<std::string> out;
    std::size_t i = 0U;
    while (i < line.size())
    {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
        {
            ++i;
        }
        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t')
        {
            ++i;
        }
        if (i > start)
        {
            out.emplace_back(line.substr(start, i - start));
        }
    }
    return out;
}

std::string FormatSettingValue(const SettingSpec& spec, const Settings& s)
{
    if (spec.type == SettingType::Bool && spec.get_bool != nullptr)
    {
        return spec.get_bool(s) ? "true" : "false";
    }
    if (spec.type == SettingType::Choice && spec.get_int != nullptr)
    {
        return std::string(ChoiceConfigName(spec, spec.get_int(s)));
    }
    if (spec.type == SettingType::IntRange && spec.get_int != nullptr)
    {
        return std::to_string(spec.get_int(s));
    }
    if (spec.type == SettingType::FloatRange && spec.get_float != nullptr)
    {
        return std::format("{:.2f}", spec.get_float(s));
    }
    if (spec.get_string != nullptr)
    {
        return spec.get_string(s);
    }
    return "?";
}

bool ApplyChoiceSetting(const SettingSpec& spec, Settings& s, std::string_view lower)
{
    for (const ChoiceOption& opt : spec.choices)
    {
        if (opt.config_name == lower || core::LowerAscii(opt.label) == lower)
        {
            spec.set_int(s, opt.value);
            return true;
        }
    }
    return false;
}

bool ApplySettingText(const SettingSpec& spec, Settings& s, std::string_view val)
{
    const std::string lower = core::LowerAscii(val);
    if (spec.type == SettingType::Bool && spec.set_bool != nullptr)
    {
        spec.set_bool(s, lower == "1" || lower == "true" || lower == "on");
        return true;
    }
    if (spec.type == SettingType::Choice && spec.set_int != nullptr)
    {
        return ApplyChoiceSetting(spec, s, lower);
    }
    if (spec.type == SettingType::IntRange && spec.set_int != nullptr)
    {
        const long parsed = std::strtol(std::string(val).c_str(), nullptr, kDecimalBase);
        const int clamped = static_cast<int>(std::clamp<long>(parsed, spec.int_min, spec.int_max));
        spec.set_int(s, clamped);
        return true;
    }
    if (spec.type == SettingType::FloatRange && spec.set_float != nullptr)
    {
        const float parsed = std::strtof(std::string(val).c_str(), nullptr);
        spec.set_float(s, std::clamp(parsed, spec.float_min, spec.float_max));
        return true;
    }
    if (spec.set_string != nullptr)
    {
        spec.set_string(s, val);
        return true;
    }
    return false;
}

void HandleGetSet(ConsoleState& st, const std::vector<std::string>& args, OverlayState& ov)
{
    if (ov.cfg.settings == nullptr || args.size() < 2U)
    {
        PushOutput(st, "usage: get <id> | set <id> <value>");
        return;
    }
    const SettingSpec* spec = FindSetting(args[1]);
    if (spec == nullptr)
    {
        PushOutput(st, "unknown setting: " + args[1]);
        return;
    }
    if (args[0] == "get")
    {
        PushOutput(st,
                   std::format("{} = {}", spec->id, FormatSettingValue(*spec, *ov.cfg.settings)));
        return;
    }
    constexpr std::size_t kSetMinArgs = 3U;
    if (args.size() < kSetMinArgs || !ApplySettingText(*spec, *ov.cfg.settings, args[2]))
    {
        PushOutput(st, "invalid value for " + std::string(spec->id));
        return;
    }
    overlay_detail::SaveCurrentSettings();
    PushOutput(st, std::format("{} = {}", spec->id, FormatSettingValue(*spec, *ov.cfg.settings)));
}

void HandleThemeCmd(ConsoleState& st, const std::vector<std::string>& args, Settings& s)
{
    if (args.size() >= 2U)
    {
        const std::string lower = core::LowerAscii(args[1]);
        s.ui_style = (lower == "modern" || lower == "neutral") ? 1 : 0;
    }
    else
    {
        s.ui_style = s.ui_style == 0 ? 1 : 0;
    }
    overlay_detail::SaveCurrentSettings();
    PushOutput(st, std::string("ui_style = ") + (s.ui_style == 0 ? "game" : "modern"));
}

void HandleHudCmd(ConsoleState& st, const std::vector<std::string>& args, Settings& s)
{
    if (args.size() < 2U)
    {
        overlay_detail::DispatchCommand(overlay_detail::OverlayCommand::CycleMetricsHud);
        PushOutput(st, std::format("metrics_hud_mode = {}", s.metrics_hud_mode));
        return;
    }
    constexpr int kHudModes = 3;
    s.metrics_hud_mode = std::clamp(
        static_cast<int>(std::strtol(args[1].c_str(), nullptr, kDecimalBase)), 0, kHudModes - 1);
    s.show_fps = s.metrics_hud_mode > 0;
    overlay_detail::SaveCurrentSettings();
    PushOutput(st, std::format("metrics_hud_mode = {}", s.metrics_hud_mode));
}

void HandleToggleShortCmds(ConsoleState& st, const std::vector<std::string>& args, OverlayState& ov)
{
    if (ov.cfg.settings == nullptr)
    {
        return;
    }
    Settings& s = *ov.cfg.settings;
    if (args[0] == "theme")
    {
        HandleThemeCmd(st, args, s);
        return;
    }
    if (args[0] == "hud")
    {
        HandleHudCmd(st, args, s);
        return;
    }
    if (args[0] == "vram")
    {
        s.debug_vram = !s.debug_vram;
        overlay_detail::SaveCurrentSettings();
        PushOutput(st, std::string("debug_vram = ") + (s.debug_vram ? "true" : "false"));
    }
}

void HandleStatusCmd(ConsoleState& st, const OverlayState& ov)
{
    const Settings* s = ov.cfg.settings;
    const char* style = (s != nullptr && s->ui_style != 0) ? "modern" : "game";
    PushOutput(st, std::format("style={} skin={} slot={} hud={}", style,
                               ov.skin_atlas.Loaded() ? "loaded" : "none", ov.active_slot,
                               s != nullptr ? s->metrics_hud_mode : 0));
}

void HandleLogCmd(ConsoleState& st, const std::vector<std::string>& args, OverlayState& ov)
{
    const auto lvl = core::Log::ParseLevel(args[1]);
    if (!lvl)
    {
        PushOutput(st, "log levels: error, warn, info, debug");
        return;
    }
    core::Log::SetLevel(*lvl);
    if (ov.cfg.settings != nullptr)
    {
        ov.cfg.settings->log_level = core::LowerAscii(args[1]);
        overlay_detail::SaveCurrentSettings();
    }
    PushOutput(st, "log.level = " + core::LowerAscii(args[1]));
}

std::vector<std::string> CollectLines(const ConsoleState& st)
{
    std::vector<std::string> lines;
    std::string tail(kLogTailBytes, '\0');
    const std::size_t n = core::Log::CopyTailUnsafe(tail);
    tail.resize(n);
    std::size_t pos = 0U;
    while (pos < tail.size())
    {
        const std::size_t nl = tail.find('\n', pos);
        const std::size_t end = nl == std::string::npos ? tail.size() : nl;
        if (end > pos)
        {
            lines.push_back(tail.substr(pos, end - pos));
        }
        if (nl == std::string::npos)
        {
            break;
        }
        pos = nl + 1U;
    }
    lines.insert(lines.end(), st.output.begin(), st.output.end());
    return lines;
}

void HandleHistoryNav(ConsoleState& st, int dir)
{
    if (st.history.empty())
    {
        return;
    }
    const int n = static_cast<int>(st.history.size());
    if (st.history_cursor < 0)
    {
        st.history_cursor = dir < 0 ? n - 1 : -1;
    }
    else
    {
        st.history_cursor = std::clamp(st.history_cursor + dir, 0, n);
    }
    st.input = (st.history_cursor >= 0 && st.history_cursor < n)
                   ? st.history[static_cast<std::size_t>(st.history_cursor)]
                   : std::string{};
}

bool HandleSimpleCmd(ConsoleState& st, std::string_view cmd)
{
    if (cmd == "help")
    {
        PushOutput(st, "commands: help, status, get <id>, set <id> <val>, log <lvl>, style, hud, "
                       "vram, clear, close");
        std::string actions = "actions:";
        for (const overlay_detail::OverlayCommandInfo& info :
             overlay_detail::OverlayCommandCatalog())
        {
            if (info.radial_assignable || info.id == overlay_detail::OverlayCommand::SoftReset)
            {
                actions += ' ';
                actions += info.name;
                actions += ',';
            }
        }
        if (actions.ends_with(','))
        {
            actions.pop_back();
        }
        PushOutput(st, std::move(actions));
        return true;
    }
    if (cmd == "clear")
    {
        st.output.clear();
        return true;
    }
    if (cmd == "close")
    {
        overlay_detail::DispatchCommand(overlay_detail::OverlayCommand::Resume);
        return true;
    }
    return false;
}

bool AppendTypedChars(ConsoleState& st, std::string_view text)
{
    constexpr unsigned char kAsciiPrintableMin = 0x20U;
    for (const char ch : text)
    {
        if (ch == '`' || ch == '~')
        {
            return true;
        }
        if (static_cast<unsigned char>(ch) >= kAsciiPrintableMin)
        {
            st.input.push_back(ch);
        }
    }
    return false;
}

void HandleConsoleNav(ConsoleState& st, const TextInputEvent& text_ev, NavMask nav_fired)
{
    if (text_ev.up)
    {
        HandleHistoryNav(st, -1);
    }
    else if (text_ev.down)
    {
        HandleHistoryNav(st, 1);
    }
    if (text_ev.page_up || (nav_fired & Bit(NavKey::Up)) != 0U)
    {
        st.scroll += 1;
    }
    if (text_ev.page_down || (nav_fired & Bit(NavKey::Down)) != 0U)
    {
        st.scroll = std::max(0, st.scroll - 1);
    }
    if ((nav_fired & Bit(NavKey::Left)) != 0U)
    {
        const int next = std::max(0, st.quick_focus - 1);
        if (next != st.quick_focus)
        {
            st.quick_focus = next;
            overlay_detail::PlayUiSfx(machine::SkinSfxId::Move);
        }
    }
    if ((nav_fired & Bit(NavKey::Right)) != 0U)
    {
        const int next = std::min(static_cast<int>(kQuickCmdCount) - 1, st.quick_focus + 1);
        if (next != st.quick_focus)
        {
            st.quick_focus = next;
            overlay_detail::PlayUiSfx(machine::SkinSfxId::Move);
        }
    }
}

void DrawConsoleLog(const Canvas& c, const ConsoleState& st, const Rect& log_box, float f,
                    const theme::UiTheme& ui_theme)
{
    const std::vector<std::string> lines = CollectLines(st);
    const float line_f =
        ui_theme.HasGameStyle() ? static_cast<float>(std::max(1, GamePixelScale(c))) * 12.0F : f;
    const float step = line_f * (ui_theme.HasGameStyle() ? 1.15F : kLineStepFrac);
    const int vis = std::max(1, static_cast<int>(log_box.H() / step));
    const int max_scroll = std::max(0, static_cast<int>(lines.size()) - vis);
    const int scroll = std::clamp(st.scroll, 0, max_scroll);
    const int end_idx = static_cast<int>(lines.size()) - scroll;
    const int start_idx = std::max(0, end_idx - vis);
    c.PushClipRect(log_box, true);
    float y = log_box.y0;
    for (int i = start_idx; i < end_idx; ++i)
    {
        const std::string fit =
            FitUiText(c, lines[static_cast<std::size_t>(i)], line_f, log_box.W(), ui_theme);
        DrawUiText(c, {log_box.x0, y}, line_f, ui_theme.text_primary, 1.0F, fit, ui_theme);
        y += step;
    }
    c.PopClipRect();
}

float DrawQuickCmdGameItem(const Canvas& c, const Rect& quick_bar, float qx, const char* label,
                           bool sel, const theme::UiTheme& ui_theme)
{
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float cf = kGameGlyphBaseH * sf;
    const Vec2 sz = MeasureUiText(c, label, cf, ui_theme, true);
    const float pad_x = sf * kGameQuickPadPx;
    const Rect box{qx, quick_bar.y0, qx + sz.x + (pad_x * kDouble), quick_bar.y1};
    if (box.x1 > quick_bar.x1)
    {
        return quick_bar.x1 + 1.0F;
    }
    DrawGameSubBox(c, box, ui_theme, kPanelAlpha, sel, false);
    DrawUiText(c, {box.x0 + pad_x, box.y0 + ((box.H() - sz.y) * kHalf)}, cf,
               sel ? ui_theme.accent : ui_theme.text_secondary, 1.0F, label, ui_theme, true, sel);
    if (sel)
    {
        c.Note(ProbeKind::Region, "focus", box);
    }
    return box.x1 + (sf * kGameQuickGapPx);
}

void DrawQuickCmdBar(const Canvas& c, const ConsoleState& st, const Rect& quick_bar, float f,
                     const theme::UiTheme& ui_theme)
{
    constexpr float kQuickBorderPx = 1.5F;
    constexpr float kQuickRadiusFrac = 0.35F;
    const bool gs = ui_theme.HasGameStyle();
    float qx = quick_bar.x0;
    for (std::size_t i = 0U; i < kQuickCmdCount && qx <= quick_bar.x1; ++i)
    {
        const bool sel = std::cmp_equal(i, st.quick_focus);
        if (gs)
        {
            qx = DrawQuickCmdGameItem(c, quick_bar, qx, kQuickCmds[i], sel, ui_theme);
            continue;
        }
        const Rect pill = DrawPillBadge(c, {qx, quick_bar.y0}, kQuickCmds[i], f,
                                        sel ? ui_theme.card_active : ui_theme.card,
                                        sel ? ui_theme.accent : ui_theme.text_secondary, 1.0F);
        if (sel)
        {
            c.Border(pill, Color(ui_theme.accent), kQuickBorderPx, f * kQuickRadiusFrac);
            c.Note(ProbeKind::Region, "focus", pill);
        }
        qx = pill.x1 + (f * kHalf);
    }
}

bool HandleCatalogCmd(ConsoleState& st, std::string_view cmd, const OverlayState& ov)
{
    const overlay_detail::OverlayCommandInfo* info = overlay_detail::FindOverlayCommand(cmd);
    if (info == nullptr)
    {
        return false;
    }
    if (ov.cfg.vanilla && info->vanilla_disabled)
    {
        PushOutput(st, "disabled in vanilla mode: " + std::string(cmd));
    }
    else
    {
        overlay_detail::DispatchCommand(info->id);
        PushOutput(st, "ran: " + std::string(info->label));
    }
    return true;
}

bool HandleShortToggleDispatch(ConsoleState& st, std::string_view cmd,
                               const std::vector<std::string>& args, OverlayState& ov)
{
    if (cmd != "style" && cmd != "theme" && cmd != "hud" && cmd != "vram")
    {
        return false;
    }
    if (cmd == "style" && ov.cfg.settings != nullptr)
    {
        HandleThemeCmd(st, args, *ov.cfg.settings);
    }
    else
    {
        HandleToggleShortCmds(st, args, ov);
    }
    overlay_detail::PlayUiSfx(machine::SkinSfxId::Confirm);
    return true;
}

}

void ExecuteConsoleCommand(ConsoleState& st, std::string_view raw_line, OverlayState& ov)
{
    const std::vector<std::string> args = SplitArgs(raw_line);
    if (args.empty())
    {
        return;
    }
    PushOutput(st, "> " + std::string(raw_line));
    const std::string cmd = core::LowerAscii(args[0]);
    if (HandleSimpleCmd(st, cmd) || HandleShortToggleDispatch(st, cmd, args, ov))
    {
        return;
    }
    if (cmd == "status")
    {
        HandleStatusCmd(st, ov);
    }
    else if (cmd == "log" && args.size() >= 2U)
    {
        HandleLogCmd(st, args, ov);
    }
    else if (cmd == "get" || cmd == "set")
    {
        HandleGetSet(st, args, ov);
    }
    else if (HandleCatalogCmd(st, cmd, ov))
    {
        overlay_detail::PlayUiSfx(machine::SkinSfxId::Decide);
    }
    else
    {
        PushOutput(st, "unknown command: " + cmd + " (try 'help')");
        overlay_detail::PlayUiSfx(machine::SkinSfxId::Error);
    }
}

bool UpdateConsole(ConsoleState& st, const TextInputEvent& text_ev, NavMask nav_fired,
                   OverlayState& ov)
{
    if (text_ev.escape || (nav_fired & Bit(NavKey::Back)) != 0U ||
        AppendTypedChars(st, text_ev.text))
    {
        return true;
    }
    if (text_ev.backspace && !st.input.empty())
    {
        st.input.pop_back();
    }
    HandleConsoleNav(st, text_ev, nav_fired);
    if (text_ev.enter)
    {
        const std::string cmd = st.input;
        st.input.clear();
        st.history_cursor = -1;
        if (!cmd.empty())
        {
            st.history.push_back(cmd);
            ExecuteConsoleCommand(st, cmd, ov);
        }
    }
    else if ((nav_fired & Bit(NavKey::Confirm)) != 0U)
    {
        ExecuteConsoleCommand(st, kQuickCmds[static_cast<std::size_t>(st.quick_focus)], ov);
    }
    return false;
}

void DrawConsole(const Canvas& c, const ConsoleState& st, Device device,
                 const Keybindings& bindings, const theme::UiTheme& ui_theme)
{
    const UiFrame& fr = c.Frame();
    const bool gs = ui_theme.HasGameStyle();
    const auto sf = static_cast<float>(GamePixelScale(c));
    const float f = gs ? (12.0F * sf) : c.Px(kFontPx);
    const float m = c.Px(kMarginPx);
    const float pad = gs ? (sf * 10.0F) : c.Px(kPadPx);
    const float radius = f * kRadiusFrac;
    constexpr float kMinConsoleEm = 14.0F;
    const float h = std::max(f * kMinConsoleEm, fr.size.y * kConsoleHeightFrac);
    const Rect panel{m, m, fr.size.x - m, std::min(fr.size.y - m, m + h)};
    c.Fill(fr.Window(), Color(Color4{0.0F, 0.0F, 0.0F, kScrimAlpha}));
    DrawThemedPanel(c, panel, ui_theme, kPanelAlpha, radius);
    c.Note(ProbeKind::Region, "console", panel);

    const float header_h = f * (gs ? 1.4F : kHeaderHeightFrac);
    const float title_x = panel.x0 + (gs ? (sf * 16.0F) : pad);
    DrawUiText(c, {title_x, panel.y0 + pad}, f, ui_theme.accent, 1.0F, "Developer Console",
               ui_theme, true);
    c.Line({panel.x0 + pad, panel.y0 + pad + header_h}, {panel.x1 - pad, panel.y0 + pad + header_h},
           Color(ui_theme.border));

    const Rect footer{panel.x0 + pad, panel.y1 - pad - (f * kFooterHeightFrac), panel.x1 - pad,
                      panel.y1 - pad};
    const Rect quick_bar{panel.x0 + pad, footer.y0 - (f * kQuickBarHeightFrac), panel.x1 - pad,
                         footer.y0 - (pad * kHalf)};
    const Rect input_box{panel.x0 + pad, quick_bar.y0 - (f * kInputHeightFrac) - (pad * kHalf),
                         panel.x1 - pad, quick_bar.y0 - (pad * kHalf)};
    const Rect log_box{panel.x0 + pad, panel.y0 + pad + header_h + (pad * kHalf), panel.x1 - pad,
                       input_box.y0 - (pad * kHalf)};

    DrawConsoleLog(c, st, log_box, f, ui_theme);
    if (gs)
    {
        DrawGameSubBox(c, input_box, ui_theme, kPanelAlpha, true, false);
    }
    else
    {
        c.Fill(input_box, Color(ui_theme.card), radius * kHalf);
        c.Border(input_box, Color(ui_theme.accent), 1.0F, radius * kHalf);
    }
    const std::string prompt = "> " + st.input + "_";
    const std::string fit_p = FitUiText(c, prompt, f, input_box.W() - f, ui_theme);
    DrawUiText(c,
               {input_box.x0 + (f * kHalf),
                input_box.y0 + ((input_box.H() - MeasureUiText(c, fit_p, f, ui_theme).y) * kHalf)},
               f, ui_theme.text_primary, 1.0F, fit_p, ui_theme);
    DrawQuickCmdBar(c, st, quick_bar, f, ui_theme);
    DrawHints(c, footer, f, kConsoleHints, bindings, device, true, &ui_theme);
}

}
