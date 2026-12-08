#include "engine/overlay_views.h"

#include "engine/keybindings.h"
#include "engine/options.h"
#include "engine/save_states.h"
#include "engine/ui_fonts.h"
#include "engine/ui_theme.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_scancode.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <format>
#include <span>
#include <string>
#include <vector>

namespace engine
{
namespace
{
constexpr float kMsPerSecond = 1000.0F;
constexpr float kP99Quantile = 0.99F;
constexpr float kCardPad = 16.0F;
constexpr float kCardGapY = 14.0F;
constexpr float kRowGapY = 8.0F;
constexpr float kPercentScale = 100.0F;
constexpr float kStickCaptureThreshold = 0.65F;
constexpr float kTriggerCaptureThreshold = 0.5F;
constexpr float kSliderRightFrac = 0.48F;
constexpr float kSliderMinWidth = 220.0F;
constexpr float kRebindBtnWidth = 176.0F;
constexpr float kActionColWidth = 175.0F;
constexpr float kSlotThumbAspect = 0.75F;
constexpr float kSlotMinCardWidth = 225.0F;
constexpr float kSlotCardExtraHeight = 112.0F;
constexpr float kSlotBtnGap = 6.0F;
constexpr float kGraphHeight = 110.0F;
constexpr float kGraphMaxMs = 33.34F;
constexpr float kTargetFrameMs = 16.68F;
constexpr float kPerfBarHeight = 10.0F;
constexpr float kHalf = 0.5F;
constexpr float kThumbRounding = 6.0F;
constexpr float kSlotBorderThickness = 2.0F;
constexpr float kCardRounding = 12.0F;
constexpr float kSlotBadgePad = 8.0F;
constexpr int kRewindOptionCount = 3;
constexpr std::array<unsigned, kRewindOptionCount> kRewindSizes = {32U, 64U, 128U};

float MeanOf(const std::array<float, RuntimeMetrics::kHistorySize>& buf, std::size_t count)
{
    if (count == 0U)
    {
        return 0.0F;
    }
    float sum = 0.0F;
    for (std::size_t i = 0; i < count; ++i)
    {
        sum += buf[i];
    }
    return sum / static_cast<float>(count);
}

float QuantileP99(const std::array<float, RuntimeMetrics::kHistorySize>& buf, std::size_t count)
{
    if (count == 0U)
    {
        return 0.0F;
    }
    std::array<float, RuntimeMetrics::kHistorySize> sorted = buf;
    const std::size_t idx =
        std::min(count - 1U, static_cast<std::size_t>(static_cast<float>(count) * kP99Quantile));
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(idx),
                     sorted.begin() + static_cast<std::ptrdiff_t>(count));
    return sorted[idx];
}

bool BeginCard(const char* id, const UiFonts& fonts, const char* title)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kCardPad, kCardPad));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, kCardRounding);
    const bool ok = ImGui::BeginChild(id, ImVec2(0.0F, 0.0F),
                                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    if (title != nullptr && title[0] != '\0')
    {
        PushUiFont(fonts.semibold);
        ImGui::TextColored(theme::kAccent, "%s", title);
        PopUiFont(fonts.semibold);
        ImGui::Dummy(ImVec2(0.0F, kRowGapY * kHalf));
    }
    return ok;
}

void EndCard()
{
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::Dummy(ImVec2(0.0F, kCardGapY));
}

bool IsModifierScancode(SDL_Scancode sc)
{
    return sc == SDL_SCANCODE_LCTRL || sc == SDL_SCANCODE_RCTRL || sc == SDL_SCANCODE_LALT ||
           sc == SDL_SCANCODE_RALT || sc == SDL_SCANCODE_LSHIFT || sc == SDL_SCANCODE_RSHIFT ||
           sc == SDL_SCANCODE_LGUI || sc == SDL_SCANCODE_RGUI;
}

std::string FormatKeyChordFromEvent(const SDL_KeyboardEvent& key)
{
    std::string out;
    if ((key.mod & SDL_KMOD_CTRL) != 0U)
    {
        out += "Ctrl+";
    }
    if ((key.mod & SDL_KMOD_ALT) != 0U)
    {
        out += "Alt+";
    }
    if ((key.mod & SDL_KMOD_SHIFT) != 0U)
    {
        out += "Shift+";
    }
    const char* name = SDL_GetScancodeName(key.scancode);
    if (name == nullptr || name[0] == '\0')
    {
        return {};
    }
    out += name;
    return out;
}

std::vector<PadToken> ActivePadTokens(const PadDeviceState& pad)
{
    std::vector<PadToken> active;
    for (std::size_t i = 1U; i < kPadTokenCount; ++i)
    {
        if (pad.buttons[i])
        {
            active.push_back(static_cast<PadToken>(i));
        }
    }
    if (pad.left_trigger >= kTriggerCaptureThreshold)
    {
        active.push_back(PadToken::LeftTrigger);
    }
    if (pad.right_trigger >= kTriggerCaptureThreshold)
    {
        active.push_back(PadToken::RightTrigger);
    }
    if (pad.left_x <= -kStickCaptureThreshold)
    {
        active.push_back(PadToken::LeftStickLeft);
    }
    else if (pad.left_x >= kStickCaptureThreshold)
    {
        active.push_back(PadToken::LeftStickRight);
    }
    if (pad.left_y <= -kStickCaptureThreshold)
    {
        active.push_back(PadToken::LeftStickUp);
    }
    else if (pad.left_y >= kStickCaptureThreshold)
    {
        active.push_back(PadToken::LeftStickDown);
    }
    return active;
}

std::string FormatPadTokenChord(std::span<const PadToken> tokens)
{
    std::string out;
    for (std::size_t i = 0; i < tokens.size(); ++i)
    {
        if (i > 0U)
        {
            out += '+';
        }
        out += PadTokenName(tokens[i]);
    }
    return out;
}

std::string ActionDisplayLabel(InputAction action)
{
    struct Label
    {
        InputAction id;
        const char* glyph;
        const char* text;
    };

    static constexpr std::array<Label, kInputActionCount> kLabels = {{
        {InputAction::Up, glyphs::kDpadUp, "D-Pad Up"},
        {InputAction::Down, glyphs::kDpadDown, "D-Pad Down"},
        {InputAction::Left, glyphs::kDpadLeft, "D-Pad Left"},
        {InputAction::Right, glyphs::kDpadRight, "D-Pad Right"},
        {InputAction::Cross, glyphs::kPsCross, "Cross (Confirm)"},
        {InputAction::Circle, glyphs::kPsCircle, "Circle (Cancel)"},
        {InputAction::Square, glyphs::kPsSquare, "Square"},
        {InputAction::Triangle, glyphs::kPsTriangle, "Triangle"},
        {InputAction::L1, glyphs::kPsL1, "L1 (Cam Left)"},
        {InputAction::R1, glyphs::kPsR1, "R1 (Cam Right)"},
        {InputAction::L2, glyphs::kPsL2, "L2"},
        {InputAction::R2, glyphs::kPsR2, "R2"},
        {InputAction::L3, glyphs::kPsL3, "L3"},
        {InputAction::R3, glyphs::kPsR3, "R3"},
        {InputAction::Start, glyphs::kStart, "Start"},
        {InputAction::Select, glyphs::kSelect, "Select"},
        {InputAction::Menu, glyphs::kGuide, "Overlay Menu"},
        {InputAction::Help, nullptr, "Controls & Help"},
        {InputAction::Radial, nullptr, "Radial Quick Menu"},
        {InputAction::FastForward, nullptr, "Fast-Forward"},
        {InputAction::QuickSave, nullptr, "Quick Save"},
        {InputAction::QuickLoad, nullptr, "Quick Load"},
        {InputAction::PrevSlot, nullptr, "Previous Save Slot"},
        {InputAction::NextSlot, nullptr, "Next Save Slot"},
        {InputAction::Rewind, nullptr, "Rewind Timeline"},
        {InputAction::Fullscreen, nullptr, "Fullscreen"},
        {InputAction::Screenshot, nullptr, "Screenshot (PNG)"},
        {InputAction::Pause, nullptr, "Quick Pause"},
        {InputAction::SoftReset, nullptr, "Soft Reset"},
        {InputAction::FastForwardCycle, nullptr, "Cycle Fast-Forward Speed"},
        {InputAction::MetricsHud, nullptr, "Cycle Live Metrics HUD"},
    }};
    for (const Label& item : kLabels)
    {
        if (item.id == action)
        {
            return item.glyph != nullptr ? (std::string(item.glyph) + "  " + item.text)
                                         : std::string(item.text);
        }
    }
    return std::string(InputActionName(action));
}

std::string JoinBindings(std::span<const std::string> list, bool as_pad)
{
    if (list.empty())
    {
        return "Unbound";
    }
    std::string out;
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        if (i > 0U)
        {
            out += ", ";
        }
        out += as_pad ? FormatPadSpecWithGlyphs(list[i]) : list[i];
    }
    return out;
}

bool DrawSliderRow(const char* label, float* value, float min_v, float max_v, const char* fmt)
{
    ImGui::PushID(label);
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float slider_w = std::max(kSliderMinWidth, avail_w * kSliderRightFrac);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(theme::kTextPrimary, "%s", label);
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         std::max(0.0F, ImGui::GetContentRegionAvail().x - slider_w));
    ImGui::SetNextItemWidth(slider_w);
    const bool changed = ImGui::SliderFloat("##slider", value, min_v, max_v, fmt);
    ImGui::PopID();
    return changed;
}

void DrawActionRow(const ActionSpec& spec, const Keybindings& bindings, RebindState& rebind)
{
    const auto idx = static_cast<std::size_t>(spec.action);
    ImGui::PushID(static_cast<int>(idx));
    ImGui::AlignTextToFramePadding();
    const std::string label = ActionDisplayLabel(spec.action);
    ImGui::TextColored(theme::kTextPrimary, "%s", label.c_str());

    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float right_start =
        std::max(kActionColWidth, avail_w - ((kRebindBtnWidth * 2.0F) + kSlotBtnGap));
    ImGui::SameLine(right_start);

    const bool cap_key = rebind.active && !rebind.for_pad && rebind.action == spec.action;
    const std::string key_text =
        cap_key ? "Press key (Esc)..." : JoinBindings(bindings.keys[idx], false);
    if (cap_key ? DrawPrimaryButton(key_text.c_str(), ImVec2(kRebindBtnWidth, 0.0F))
                : DrawSecondaryButton(key_text.c_str(), ImVec2(kRebindBtnWidth, 0.0F)))
    {
        rebind.Begin(spec.action, false);
    }

    ImGui::SameLine(0.0F, kSlotBtnGap);
    const bool cap_pad = rebind.active && rebind.for_pad && rebind.action == spec.action;
    const std::string pad_text =
        cap_pad ? "Press pad (Esc)..." : JoinBindings(bindings.pad[idx], true);
    if (cap_pad ? DrawPrimaryButton(pad_text.c_str(), ImVec2(kRebindBtnWidth, 0.0F))
                : DrawSecondaryButton(pad_text.c_str(), ImVec2(kRebindBtnWidth, 0.0F)))
    {
        rebind.Begin(spec.action, true);
    }
    ImGui::PopID();
}

void DrawMetricLine(const char* name, const std::string& value,
                    ImVec4 val_col = theme::kTextPrimary)
{
    ImGui::TextColored(theme::kTextSecondary, "%s", name);
    ImGui::SameLine();
    const float val_w = ImGui::CalcTextSize(value.c_str()).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         std::max(0.0F, ImGui::GetContentRegionAvail().x - val_w));
    ImGui::TextColored(val_col, "%s", value.c_str());
}

void DrawFrameTimeGraph(const RuntimeMetrics& metrics)
{
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 end(pos.x + w, pos.y + kGraphHeight);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(pos, end, ImGui::ColorConvertFloat4ToU32(theme::kRail), kThumbRounding);
    dl->AddRect(pos, end, ImGui::ColorConvertFloat4ToU32(theme::kBorder), kThumbRounding);

    // 16.68 ms (60 Hz) target line.
    const float target_y = end.y - ((kTargetFrameMs / kGraphMaxMs) * kGraphHeight);
    dl->AddLine(ImVec2(pos.x + 1.0F, target_y), ImVec2(end.x - 1.0F, target_y),
                ImGui::ColorConvertFloat4ToU32(theme::kAccentTint), 1.0F);

    if (metrics.count > 1U)
    {
        const float step_x = w / static_cast<float>(RuntimeMetrics::kHistorySize - 1U);
        const std::size_t start = (metrics.head + RuntimeMetrics::kHistorySize - metrics.count) %
                                  RuntimeMetrics::kHistorySize;
        for (std::size_t i = 1U; i < metrics.count; ++i)
        {
            const std::size_t a = (start + i - 1U) % RuntimeMetrics::kHistorySize;
            const std::size_t b = (start + i) % RuntimeMetrics::kHistorySize;
            const float x0 = pos.x + (static_cast<float>(i - 1U) * step_x);
            const float x1 = pos.x + (static_cast<float>(i) * step_x);
            const float y0 =
                end.y - (std::clamp(metrics.frame_ms[a] / kGraphMaxMs, 0.0F, 1.0F) * kGraphHeight);
            const float y1 =
                end.y - (std::clamp(metrics.frame_ms[b] / kGraphMaxMs, 0.0F, 1.0F) * kGraphHeight);
            dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1),
                        ImGui::ColorConvertFloat4ToU32(theme::kAccent), kSlotBorderThickness);
        }
    }
    ImGui::Dummy(ImVec2(w, kGraphHeight));
}

void DrawSlotThumbnail(const SaveSlotCard& card, float width)
{
    const float height = width * kSlotThumbAspect;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 end(pos.x + width, pos.y + height);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    if (card.texture != nullptr && card.summary.occupied && !card.summary.corrupted)
    {
        dl->AddImageRounded(reinterpret_cast<ImTextureID>(card.texture), pos, end,
                            ImVec2(0.0F, 0.0F), ImVec2(1.0F, 1.0F), IM_COL32_WHITE, kThumbRounding);
        dl->AddRect(pos, end, ImGui::ColorConvertFloat4ToU32(theme::kBorder), kThumbRounding);
    }
    else
    {
        dl->AddRectFilled(pos, end, ImGui::ColorConvertFloat4ToU32(theme::kRail), kThumbRounding);
        dl->AddRect(pos, end, ImGui::ColorConvertFloat4ToU32(theme::kBorder), kThumbRounding);
        const char* placeholder = card.summary.corrupted ? "Corrupted State" : "Empty Slot";
        const ImVec4 col = card.summary.corrupted ? theme::kDanger : theme::kTextMuted;
        const ImVec2 txt = ImGui::CalcTextSize(placeholder);
        dl->AddText(ImVec2(pos.x + ((width - txt.x) * kHalf), pos.y + ((height - txt.y) * kHalf)),
                    ImGui::ColorConvertFloat4ToU32(col), placeholder);
    }
    ImGui::Dummy(ImVec2(width, height));
}

void DrawSlotCardHeader(const UiFonts& fonts, const SaveSlotSummary& sum, bool is_active)
{
    PushUiFont(fonts.semibold);
    const std::string header = std::format("Slot {}", sum.slot);
    ImGui::TextColored(is_active ? theme::kAccent : theme::kTextPrimary, "%s", header.c_str());
    PopUiFont(fonts.semibold);
    ImGui::SameLine();
    if (is_active)
    {
        DrawBadgePill("Quick", theme::kAccentTint, theme::kAccent);
        return;
    }
    const std::string meta = sum.occupied ? FormatSlotTimestamp(sum.timestamp_sec) : "Empty";
    const float mw = ImGui::CalcTextSize(meta.c_str()).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         std::max(0.0F, ImGui::GetContentRegionAvail().x - mw));
    ImGui::TextColored(theme::kTextSecondary, "%s", meta.c_str());
}

void DrawSlotCardButtons(const SaveSlotSummary& sum, float thumb_w, int& active_slot, int& save_req,
                         int& load_req, int& delete_req)
{
    constexpr float kButtonsPerRow = 3.0F;
    const float btn_w = (thumb_w - (kSlotBtnGap * 2.0F)) / kButtonsPerRow;
    if (DrawPrimaryButton("Save", ImVec2(btn_w, 0.0F)))
    {
        active_slot = sum.slot;
        save_req = sum.slot;
    }
    ImGui::SameLine(0.0F, kSlotBtnGap);
    ImGui::BeginDisabled(!sum.occupied || sum.corrupted);
    if (DrawSecondaryButton("Load", ImVec2(btn_w, 0.0F)))
    {
        active_slot = sum.slot;
        load_req = sum.slot;
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0F, kSlotBtnGap);
    ImGui::BeginDisabled(!sum.occupied);
    if (DrawDangerButton("Del", ImVec2(btn_w, 0.0F)))
    {
        delete_req = sum.slot;
    }
    ImGui::EndDisabled();
}

void DrawSingleSlotCard(const UiFonts& fonts, const SaveSlotCard& card, float card_w,
                        int& active_slot, int& save_req, int& load_req, int& delete_req)
{
    const bool is_active = (card.summary.slot == active_slot);
    const float thumb_w = card_w - (kCardPad * 2.0F);
    const float card_h = (thumb_w * kSlotThumbAspect) + kSlotCardExtraHeight;

    ImGui::PushID(card.summary.slot);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kCardPad, kCardPad));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, kCardRounding);
    ImGui::PushStyleColor(ImGuiCol_Border, is_active ? theme::kAccent : theme::kBorder);
    ImGui::BeginChild("##slot_card", ImVec2(card_w, card_h), ImGuiChildFlags_Borders);
    DrawSlotCardHeader(fonts, card.summary, is_active);
    DrawSlotThumbnail(card, thumb_w);
    if (is_active && card.summary.occupied)
    {
        const std::string stamp = FormatSlotTimestamp(card.summary.timestamp_sec);
        ImGui::TextColored(theme::kTextSecondary, "%s  •  Frame %u", stamp.c_str(),
                           card.summary.frame);
    }
    else
    {
        ImGui::Dummy(ImVec2(0.0F, kSlotBadgePad));
    }
    DrawSlotCardButtons(card.summary, thumb_w, active_slot, save_req, load_req, delete_req);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImGui::PopID();
}

constexpr std::size_t kFfSpeedCount = 5U;
constexpr std::array<unsigned, kFfSpeedCount> kFfSpeedValues = {2U, 3U, 4U, 8U,
                                                                kUncappedFastForwardSpeed};

int FastForwardSpeedIndex(unsigned speed)
{
    for (std::size_t i = 0; i < kFfSpeedValues.size(); ++i)
    {
        if (kFfSpeedValues[i] == speed)
        {
            return static_cast<int>(i);
        }
    }
    return 2; // 4x default
}

int RewindBufferIndex(unsigned mb)
{
    if (mb <= kRewindSizes[0])
    {
        return 0;
    }
    return mb >= kRewindSizes[2] ? 2 : 1;
}

void DrawActionGroupCard(const UiFonts& fonts, const char* id, const char* title, bool pad_buttons,
                         const Keybindings& bindings, RebindState& rebind)
{
    if (BeginCard(id, fonts, title))
    {
        for (const ActionSpec& spec : ActionRegistry())
        {
            if (spec.is_pad_button == pad_buttons)
            {
                DrawActionRow(spec, bindings, rebind);
            }
        }
    }
    EndCard();
}

void DrawPerfAudioCard(const UiFonts& fonts, const RuntimeMetrics& metrics)
{
    if (BeginCard("##perf_audio", fonts, "AUDIO SPSC RING & SPU"))
    {
        DrawMetricLine("Ring Fill",
                       std::format("{:.1f} ms  ({:.0f}%)", metrics.audio.ring_fill_ms,
                                   metrics.audio.ring_fill_pct),
                       theme::kTextPrimary);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, theme::kAccent);
        ImGui::ProgressBar(metrics.audio.ring_fill_pct / kPercentScale,
                           ImVec2(-1.0F, kPerfBarHeight), "");
        ImGui::PopStyleColor();
        DrawMetricLine("Latency (Ring + HW)",
                       std::format("{:.1f} ms  (HW {:.1f} ms)", metrics.audio.total_latency_ms,
                                   metrics.audio.hardware_period_ms));
        DrawMetricLine("PI Rate Control Ratio", std::format("{:.4f}x", metrics.audio.drc_ratio));
        DrawMetricLine("Active SPU Voices", std::format("{} / 24", metrics.audio.active_voices));
        const ImVec4 pop_col = (metrics.audio.underruns + metrics.audio.overflows) == 0U
                                   ? theme::kTextPrimary
                                   : theme::kAccent;
        DrawMetricLine("Underruns / Overflows",
                       std::format("{}  /  {}", metrics.audio.underruns, metrics.audio.overflows),
                       pop_col);
    }
    EndCard();
}

}

void RuntimeMetrics::PushFrame(float frame, float sim, float gpu, float present, float sim_rate)
{
    frame_ms[head] = frame;
    sim_ms[head] = sim;
    gpu_ms[head] = gpu;
    head = (head + 1U) % kHistorySize;
    count = std::min(count + 1U, kHistorySize);

    frame_avg_ms = MeanOf(frame_ms, count);
    frame_p99_ms = QuantileP99(frame_ms, count);
    sim_avg_ms = MeanOf(sim_ms, count);
    gpu_avg_ms = MeanOf(gpu_ms, count);
    present_ms = present;
    display_fps = frame_avg_ms > 0.0F ? (kMsPerSecond / frame_avg_ms) : 0.0F;
    sim_vblanks_per_sec = sim_rate;
}

void RebindState::Begin(InputAction target, bool pad_mode)
{
    active = true;
    for_pad = pad_mode;
    action = target;
    waiting_release = pad_mode;
    peak_pad_chord.clear();
}

void RebindState::Cancel()
{
    active = false;
    action = InputAction::Count;
    waiting_release = false;
    peak_pad_chord.clear();
}

bool RebindState::HandleSdlEvent(const SDL_Event* event, Keybindings& bindings)
{
    if (!active || event == nullptr || event->type != SDL_EVENT_KEY_DOWN || event->key.repeat)
    {
        return false;
    }
    if (event->key.scancode == SDL_SCANCODE_ESCAPE)
    {
        Cancel();
        return false;
    }
    const auto idx = static_cast<std::size_t>(action);
    if (event->key.scancode == SDL_SCANCODE_BACKSPACE)
    {
        if (for_pad)
        {
            bindings.pad[idx].clear();
        }
        else
        {
            bindings.keys[idx].clear();
        }
        Cancel();
        return true;
    }
    if (for_pad || IsModifierScancode(event->key.scancode))
    {
        return false;
    }
    const std::string spec = FormatKeyChordFromEvent(event->key);
    if (spec.empty())
    {
        return false;
    }
    bindings.keys[idx] = {spec};
    Cancel();
    return true;
}

bool RebindState::PollGamepadCapture(const PadDeviceState& pad, Keybindings& bindings)
{
    if (!active || !for_pad)
    {
        return false;
    }
    const std::vector<PadToken> cur = ActivePadTokens(pad);
    if (waiting_release)
    {
        if (cur.empty())
        {
            waiting_release = false;
        }
        return false;
    }
    if (cur.size() > peak_pad_chord.size())
    {
        peak_pad_chord = cur;
        return false;
    }
    if (!peak_pad_chord.empty() && cur.size() < peak_pad_chord.size())
    {
        const std::string spec = FormatPadTokenChord(peak_pad_chord);
        if (!spec.empty())
        {
            bindings.pad[static_cast<std::size_t>(action)] = {spec};
        }
        Cancel();
        return !spec.empty();
    }
    return false;
}

bool DrawVideoSettingsView(const UiFonts& fonts, Settings& settings)
{
    bool changed = false;
    DrawSectionHeader(fonts, "Video Settings",
                      "Adjust internal rendering scale, aspect ratio, filtering and sync.");

    if (BeginCard("##video_render", fonts, "RENDERING"))
    {
        static constexpr std::array<const char*, 9> kResLabels = {
            "Auto", "1x", "2x", "3x", "4x", "5x", "6x", "7x", "8x",
        };
        int res_idx = static_cast<int>(std::min(settings.internal_res, kMaxInternalResSetting));
        if (DrawChoiceRow("Internal Resolution", &res_idx, kResLabels))
        {
            settings.internal_res = static_cast<unsigned>(res_idx);
            changed = true;
        }
        static constexpr std::array<const char*, 3> kAspectLabels = {"4:3 Display", "Native",
                                                                     "Fill"};
        changed |= DrawChoiceRow("Aspect Ratio", &settings.aspect_mode, kAspectLabels);

        int filter_idx = settings.linear_filter ? 1 : 0;
        static constexpr std::array<const char*, 2> kFilterLabels = {"Nearest", "Bilinear"};
        if (DrawChoiceRow("Scaling Filter", &filter_idx, kFilterLabels))
        {
            settings.linear_filter = (filter_idx == 1);
            changed = true;
        }
        static constexpr std::array<const char*, 3> kDitherLabels = {"Auto", "Off", "On"};
        changed |= DrawChoiceRow("Color Dithering", &settings.dither_mode, kDitherLabels);
    }
    EndCard();

    if (BeginCard("##video_display", fonts, "DISPLAY & DIAGNOSTICS"))
    {
        changed |= DrawToggleRow("Fullscreen", "Toggle borderless fullscreen (F11 / Alt+Enter)",
                                 &settings.fullscreen);
        static constexpr std::array<const char*, 3> kVsyncLabels = {"Auto", "Off", "On"};
        changed |= DrawChoiceRow("VSync", &settings.vsync_mode, kVsyncLabels);
        static constexpr std::array<const char*, 3> kHudLabels = {"Off", "Compact", "Full Systems"};
        if (DrawChoiceRow("Live Metrics HUD (F8)", &settings.metrics_hud_mode, kHudLabels))
        {
            settings.show_fps = (settings.metrics_hud_mode > 0);
            changed = true;
        }
        changed |= DrawToggleRow("Debug VRAM View", "Display the full 1024x512 PS1 framebuffer",
                                 &settings.debug_vram);
    }
    EndCard();
    return changed;
}

bool DrawAudioSettingsView(const UiFonts& fonts, Settings& settings)
{
    bool changed = false;
    DrawSectionHeader(fonts, "Audio Settings",
                      "Lock-free real-time SPU + XA playback with smooth rate control.");

    if (BeginCard("##audio_out", fonts, "SOUND OUTPUT"))
    {
        float vol_pct = settings.volume * kPercentScale;
        if (DrawSliderRow("Master Volume", &vol_pct, 0.0F, kPercentScale, "%.0f%%"))
        {
            settings.volume = std::clamp(vol_pct / kPercentScale, 0.0F, 1.0F);
            changed = true;
        }
        changed |= DrawToggleRow("Mute Audio", "Silence all game music and sound effects",
                                 &settings.muted);
        changed |= DrawToggleRow("Mute When Unfocused",
                                 "Automatically silence audio when the window loses focus",
                                 &settings.mute_on_focus_loss);
        changed |= DrawToggleRow("Pause When Unfocused",
                                 "Pause simulation when switching to another window",
                                 &settings.pause_on_focus_loss);
    }
    EndCard();
    return changed;
}

bool DrawGameplaySettingsCard(const UiFonts& fonts, Settings& settings,
                              const RuntimeMetrics* metrics)
{
    bool changed = false;
    if (BeginCard("##gameplay_card", fonts, "FAST-FORWARD & REWIND"))
    {
        int ff_idx = FastForwardSpeedIndex(settings.fast_forward_speed);
        static constexpr std::array<const char*, kFfSpeedCount> kFfSpeeds = {"2x", "3x", "4x", "8x",
                                                                             "Uncapped"};
        if (DrawChoiceRow("Fast-Forward Speed", &ff_idx, kFfSpeeds))
        {
            settings.fast_forward_speed = kFfSpeedValues[static_cast<std::size_t>(ff_idx)];
            changed = true;
        }
        int ff_mode = settings.fast_forward_toggle ? 1 : 0;
        static constexpr std::array<const char*, 2> kFfModes = {"Hold", "Toggle"};
        if (DrawChoiceRow("Fast-Forward Mode", &ff_mode, kFfModes))
        {
            settings.fast_forward_toggle = (ff_mode == 1);
            changed = true;
        }
        changed |= DrawToggleRow("Mute During Fast-Forward",
                                 "Silence audio while speeding through battles or cutscenes",
                                 &settings.mute_fast_forward);
        changed |= DrawToggleRow("Fast CD Loading",
                                 "Accelerate non-audio disc reads for near-instant area/boot loads",
                                 &settings.fast_cd_load);
        changed |= DrawToggleRow("Enable Rewind History",
                                 "Record delta snapshots for the F4 visual rewind bar",
                                 &settings.rewind_enabled);
        int buf_idx = RewindBufferIndex(settings.rewind_buffer_mb);
        static constexpr std::array<const char*, kRewindOptionCount> kRewindLabels = {
            "32 MB", "64 MB", "128 MB"};
        if (DrawChoiceRow("Rewind Buffer Size", &buf_idx, kRewindLabels))
        {
            settings.rewind_buffer_mb = kRewindSizes[static_cast<std::size_t>(buf_idx)];
            changed = true;
        }
        if (metrics != nullptr)
        {
            const std::string usage = std::format(
                "{:.1f} / {:.0f} MB  ({:.1f}s, {} snapshots)", metrics->rewind_used_mb,
                metrics->rewind_budget_mb, metrics->rewind_seconds, metrics->rewind_frames);
            DrawMetricLine("Current Rewind Buffer", usage, theme::kAccent);
        }
    }
    EndCard();
    return changed;
}

bool DrawControlsAndHelpView(const UiFonts& fonts, Keybindings& bindings, RebindState& rebind,
                             bool& reset_requested)
{
    bool changed = false;
    const std::string subtitle = std::format(
        "{} / Click or Enter to rebind  •  {} / Esc cancels  •  Backspace unbinds  •  {} Menu",
        glyphs::kPsCross, glyphs::kPsCircle, glyphs::kGuide);
    DrawSectionHeader(fonts, "Controls & Help", subtitle.c_str());
    DrawActionGroupCard(fonts, "##controls_pad", "PLAYSTATION CONTROLLER", true, bindings, rebind);
    DrawActionGroupCard(fonts, "##controls_shell", "OVERLAY & HOTKEYS", false, bindings, rebind);
    if (BeginCard("##controls_sticks", fonts, "ANALOG STICKS & TRIGGERS"))
    {
        const auto specs = InputSettingsRegistry();
        const std::array<float*, 4> fields = {
            &bindings.sticks.left_deadzone,
            &bindings.sticks.left_diagonal,
            &bindings.sticks.right_deadzone,
            &bindings.sticks.trigger_threshold,
        };
        for (std::size_t i = 0; i < specs.size(); ++i)
        {
            const std::string label(specs[i].description);
            changed |= DrawSliderRow(label.c_str(), fields[i], specs[i].min_value,
                                     specs[i].max_value, "%.2f");
        }
        ImGui::Dummy(ImVec2(0.0F, kRowGapY));
        if (DrawDangerButton("Reset All Controls to Defaults"))
        {
            reset_requested = true;
        }
    }
    EndCard();
    return changed;
}

void DrawPerformanceView(const UiFonts& fonts, const RuntimeMetrics& metrics)
{
    DrawSectionHeader(fonts, "Performance & Telemetry",
                      "Live zero-allocation frame timing, audio ring health and GPU statistics.");
    if (BeginCard("##perf_timing", fonts, "FRAME TIMING (128-FRAME HISTORY)"))
    {
        DrawFrameTimeGraph(metrics);
        ImGui::Dummy(ImVec2(0.0F, kRowGapY));
        DrawMetricLine("Display FPS", std::format("{:.1f} fps", metrics.display_fps),
                       theme::kAccent);
        DrawMetricLine("Simulation Rate",
                       std::format("{:.1f} VBlanks/s", metrics.sim_vblanks_per_sec));
        DrawMetricLine(
            "Frame Time (Avg / P99)",
            std::format("{:.2f} ms  /  {:.2f} ms", metrics.frame_avg_ms, metrics.frame_p99_ms));
        DrawMetricLine("Sim / GPU / Present",
                       std::format("{:.2f} ms  /  {:.2f} ms  /  {:.2f} ms", metrics.sim_avg_ms,
                                   metrics.gpu_avg_ms, metrics.present_ms));
    }
    EndCard();
    DrawPerfAudioCard(fonts, metrics);
    if (BeginCard("##perf_gpu", fonts, "GPU, INPUT & REWIND"))
    {
        DrawMetricLine("Internal Resolution",
                       std::format("{}x  ({})", metrics.internal_res,
                                   metrics.driver_vsync ? "Driver VSync" : "Frame Limiter"));
        DrawMetricLine("Batches / Triangles / Hazards",
                       std::format("{}  /  {}  /  {}", metrics.gpu_batches, metrics.gpu_triangles,
                                   metrics.gpu_hazard_flushes));
        DrawMetricLine("CD Sector Cache", std::format("{:.1f}% hit", metrics.cd_cache_hit_pct));
        DrawMetricLine("Connected Gamepads",
                       std::format("{}  ({:.0f} us poll)", metrics.connected_gamepads,
                                   metrics.gamepad_poll_us));
        DrawMetricLine("Rewind Buffer",
                       std::format("{:.1f} / {:.0f} MB  ({:.1f}s)", metrics.rewind_used_mb,
                                   metrics.rewind_budget_mb, metrics.rewind_seconds));
    }
    EndCard();
}

void DrawSaveStatesView(const UiFonts& fonts, std::span<const SaveSlotCard> slots, int& active_slot,
                        int& save_slot_req, int& load_slot_req, int& delete_slot_req)
{
    DrawSectionHeader(fonts, "Save States",
                      "Instant slots (1-10) stored separately from PlayStation .mcr memory cards.");

    const std::string quick_label =
        std::format("Active Quick Slot: {}  (F5 Save  •  F7 Load)", active_slot);
    DrawBadgePill(quick_label.c_str(), theme::kAccentTint, theme::kAccent);
    ImGui::SameLine();
    DrawBadgePill("F2 / F3 Cycle Slots", theme::kCard, theme::kTextSecondary);
    ImGui::Dummy(ImVec2(0.0F, kRowGapY));

    const float avail_w = ImGui::GetContentRegionAvail().x;
    const int cols = std::max(1, std::min(3, static_cast<int>(avail_w / kSlotMinCardWidth)));
    const float card_w =
        (avail_w - (static_cast<float>(cols - 1) * kCardGapY)) / static_cast<float>(cols);

    for (std::size_t i = 0; i < slots.size(); ++i)
    {
        if (static_cast<int>(i) % cols != 0)
        {
            ImGui::SameLine(0.0F, kCardGapY);
        }
        DrawSingleSlotCard(fonts, slots[i], card_w, active_slot, save_slot_req, load_slot_req,
                           delete_slot_req);
    }
}

}
