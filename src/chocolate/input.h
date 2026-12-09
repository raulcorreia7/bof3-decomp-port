#pragma once

#include "core/raii.h"
#include "frontend/host.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Gamepad;
union SDL_Event;

namespace chocolate
{

struct ScriptAction
{
    enum class Kind : std::uint8_t
    {
        Hold,
        WaitVBlanks,
        WaitImage,
        PressEvery,
        AtRange,
    };

    Kind kind = Kind::Hold;
    std::int64_t start = 0;
    std::int64_t end = 0;
    std::int64_t period = 0;
    std::uint16_t mask = 0;
    std::string image{};
};

struct InputScript
{
    std::vector<ScriptAction> actions;
};

using EventLookupFn = std::optional<std::int64_t> (*)(std::string_view event, void* ctx);

[[nodiscard]] bool ParseInputScript(std::string_view text, InputScript& out);
[[nodiscard]] std::uint16_t SampleInputScript(const InputScript& script, std::int64_t vblank,
                                              EventLookupFn lookup, void* ctx) noexcept;

class ChocolateInput final : public psx::IEventListener
{
public:
    static constexpr std::size_t kMaxGamepads = 4U;

    ChocolateInput() = default;
    ~ChocolateInput() override;

    ChocolateInput(const ChocolateInput&) = delete;
    ChocolateInput& operator=(const ChocolateInput&) = delete;

    void Open(bool initial_integer_scale);
    void Close();

    void OnEvent(const SDL_Event& event) override;
    [[nodiscard]] std::uint16_t PollPort1();
    [[nodiscard]] bool ConsumeScaleToggle(bool& integer_scale_out) noexcept;

private:
    struct GamepadDeleter
    {
        void operator()(SDL_Gamepad* pad) const noexcept;
    };

    struct PadSlot
    {
        std::uint32_t id = 0;
        core::UniqueHandle<SDL_Gamepad, GamepadDeleter> pad;
    };

    void AddGamepad(std::uint32_t id);
    void RemoveGamepad(std::uint32_t id);
    [[nodiscard]] std::uint16_t PollGamepads() const;
    [[nodiscard]] static std::uint16_t PollKeyboard();

    std::array<PadSlot, kMaxGamepads> m_pads{};
    std::size_t m_pad_count = 0;
    bool m_active = false;
    bool m_integer_scale = false;
    bool m_scale_dirty = false;
};

} // namespace chocolate
