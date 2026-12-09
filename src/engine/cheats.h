#pragma once

#include "engine/features.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace engine
{

inline constexpr int kMinCheatMultiplier = 1;
inline constexpr int kMaxCheatMultiplier = 10;
inline constexpr std::uint32_t kTurboConfirmDelayFrames = 12U;

struct TurboConfirm
{
    std::int64_t last_frame = -1;
    std::uint32_t held_frames = 0U;

    void Reset() noexcept
    {
        last_frame = -1;
        held_frames = 0U;
    }

    [[nodiscard]] std::uint16_t Apply(std::uint16_t port1, bool enabled, std::int64_t frame,
                                      std::uint16_t confirm_bit) noexcept;
};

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
    void (*apply_fast_story)(bool enabled) = nullptr;
    bool (*read_party_pos)(std::int32_t& x, std::int32_t& y) = nullptr;
};

[[nodiscard]] int ClampCheatMultiplier(int value) noexcept;

class CCheats final : public IFeature
{
public:
    explicit CCheats(const GameCheats* hooks = nullptr) noexcept;

    [[nodiscard]] std::string_view Name() const noexcept override { return "cheats"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void Enable() override { m_enabled = true; }

    void Disable() override
    {
        m_enabled = false;
        m_restore_party_pending = false;
        m_max_zenny_pending = false;
    }

    void BindHooks(const GameCheats* hooks) noexcept { m_hooks = hooks; }

    void SetSettings(const CheatSettings& settings) noexcept;

    [[nodiscard]] const CheatSettings& Settings() const noexcept { return m_settings; }

    void RequestRestoreParty() noexcept { m_restore_party_pending = true; }

    void RequestMaxZenny() noexcept { m_max_zenny_pending = true; }

    void BeforeFrame();

    void OnVBlank(const FeatureVBlankContext& ctx) override;

    void OnSettings(const engine::Settings& settings) override;

private:
    const GameCheats* m_hooks = nullptr;
    CheatSettings m_settings{};
    bool m_enabled = false;
    bool m_restore_party_pending = false;
    bool m_max_zenny_pending = false;
};

struct CheatActionSpec
{
    std::string_view id;
    std::string_view label;
};

[[nodiscard]] std::span<const CheatActionSpec> CheatActions() noexcept;

[[nodiscard]] const CheatActionSpec* FindCheatAction(std::string_view id) noexcept;

bool InvokeCheatAction(std::string_view id, CCheats* cheats, Settings* settings) noexcept;

} // namespace engine
