#pragma once

#include "engine/plugin.h"

#include <cstdint>
#include <string_view>

namespace engine
{

inline constexpr int kMinCheatMultiplier = 1;
inline constexpr int kMaxCheatMultiplier = 10;

struct CheatSettings
{
    bool no_random_encounters = false;
    int exp_multiplier = 1;
    int zenny_multiplier = 1;
    int drop_rate_multiplier = 1;

    [[nodiscard]] constexpr bool operator==(const CheatSettings&) const noexcept = default;

    [[nodiscard]] constexpr bool IsVanilla() const noexcept
    {
        return !no_random_encounters && exp_multiplier == 1 && zenny_multiplier == 1 &&
               drop_rate_multiplier == 1;
    }
};

struct GameCheats
{
    void (*set_no_encounters)(bool enabled) = nullptr;
    void (*restore_party_hp_ap)() = nullptr;
    void (*grant_max_zenny)() = nullptr;
    void (*apply_multipliers)(int exp_mult, int zenny_mult, int drop_mult) = nullptr;
};

[[nodiscard]] int ClampCheatMultiplier(int value) noexcept;

[[nodiscard]] std::uint16_t ApplyTurboConfirmBit(std::uint16_t port1, bool turbo_enabled,
                                                 std::int64_t game_frame,
                                                 std::uint16_t confirm_bit) noexcept;

class CCheats final : public IPlugin
{
public:
    explicit CCheats(const GameCheats* hooks = nullptr) noexcept;

    [[nodiscard]] std::string_view Name() const noexcept override { return "cheats"; }

    void BindHooks(const GameCheats* hooks) noexcept { m_hooks = hooks; }

    void SetSettings(const CheatSettings& settings) noexcept;

    [[nodiscard]] const CheatSettings& Settings() const noexcept { return m_settings; }

    void RequestRestoreParty() noexcept { m_restore_party_pending = true; }

    void RequestMaxZenny() noexcept { m_max_zenny_pending = true; }

    void BeforeFrame() override;

private:
    const GameCheats* m_hooks = nullptr;
    CheatSettings m_settings{};
    bool m_restore_party_pending = false;
    bool m_max_zenny_pending = false;
};

}
