#pragma once

#include <imgui.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace engine
{

enum class UINavAction : std::uint8_t
{
    Up = 0,
    Down,
    Left,
    Right,
    Confirm,
    Cancel,
    TabPrev,
    TabNext,
    Count,
};

constexpr std::size_t kUINavActionCount = static_cast<std::size_t>(UINavAction::Count);

struct UINavMapping
{
    UINavAction action = UINavAction::Up;
    ImGuiKey imgui_key = ImGuiKey_None;
    ImGuiKey alt_key = ImGuiKey_None;
};

constexpr std::array<UINavMapping, kUINavActionCount> kUINavTable = {{
    {UINavAction::Up, ImGuiKey_GamepadDpadUp, ImGuiKey_UpArrow},
    {UINavAction::Down, ImGuiKey_GamepadDpadDown, ImGuiKey_DownArrow},
    {UINavAction::Left, ImGuiKey_GamepadDpadLeft, ImGuiKey_LeftArrow},
    {UINavAction::Right, ImGuiKey_GamepadDpadRight, ImGuiKey_RightArrow},
    {UINavAction::Confirm, ImGuiKey_GamepadFaceDown, ImGuiKey_Enter},
    {UINavAction::Cancel, ImGuiKey_GamepadFaceRight, ImGuiKey_Escape},
    {UINavAction::TabPrev, ImGuiKey_GamepadL1, ImGuiKey_Q},
    {UINavAction::TabNext, ImGuiKey_GamepadR1, ImGuiKey_E},
}};

class CImGuiNav
{
public:
    static constexpr ImGuiKey PrimaryKey(UINavAction action) noexcept
    {
        return kUINavTable[static_cast<std::size_t>(action)].imgui_key;
    }

    static constexpr ImGuiKey AltKey(UINavAction action) noexcept
    {
        return kUINavTable[static_cast<std::size_t>(action)].alt_key;
    }

    static void ConfigureIO(ImGuiIO& io) noexcept;
    static void FeedAction(ImGuiIO& io, UINavAction action, bool down) noexcept;
    static bool IsActionPressed(UINavAction action) noexcept;
    static int TabStepDelta(bool l1_pressed, bool r1_pressed, bool capture_text) noexcept;
};

}
