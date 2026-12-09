#include "engine/overlay_views.h"

#include "engine/keybindings.h"
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_scancode.h>

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace engine
{
namespace
{
constexpr float kStickCaptureThreshold = 0.65F;
constexpr float kTriggerCaptureThreshold = 0.5F;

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

void AppendAxisToken(float value, PadToken neg, PadToken pos, std::vector<PadToken>& out)
{
    if (value <= -kStickCaptureThreshold)
    {
        out.push_back(neg);
    }
    else if (value >= kStickCaptureThreshold)
    {
        out.push_back(pos);
    }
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
    AppendAxisToken(pad.left_x, PadToken::LeftStickLeft, PadToken::LeftStickRight, active);
    AppendAxisToken(pad.left_y, PadToken::LeftStickUp, PadToken::LeftStickDown, active);
    AppendAxisToken(pad.right_x, PadToken::RightStickLeft, PadToken::RightStickRight, active);
    AppendAxisToken(pad.right_y, PadToken::RightStickUp, PadToken::RightStickDown, active);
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

}
