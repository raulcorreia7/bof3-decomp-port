#include "engine/ui/nav.h"

#include <cstddef>

namespace engine
{

void CImGuiNav::ConfigureIO(ImGuiIO& io) noexcept
{
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
}

void CImGuiNav::FeedAction(ImGuiIO& io, UINavAction action, bool down) noexcept
{
    io.AddKeyEvent(PrimaryKey(action), down);
}

bool CImGuiNav::IsActionPressed(UINavAction action) noexcept
{
    const auto& entry = kUINavTable[static_cast<std::size_t>(action)];
    return ImGui::IsKeyPressed(entry.imgui_key, false) || ImGui::IsKeyPressed(entry.alt_key, false);
}

int CImGuiNav::TabStepDelta(bool l1_pressed, bool r1_pressed, bool capture_text) noexcept
{
    if (capture_text)
    {
        return 0;
    }
    int delta = 0;
    if (l1_pressed)
    {
        --delta;
    }
    if (r1_pressed)
    {
        ++delta;
    }
    return delta;
}

}
