#pragma once

#include "engine/features.h"
#include "machine/game.h"

#include <cstdint>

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

[[nodiscard]] int ClampCheatMultiplier(int value) noexcept;

class CCheats final : public IFeature
{
public:
    explicit CCheats(const machine::GameCheats* hooks = nullptr) noexcept;

    [[nodiscard]] std::string_view Name() const noexcept override { return "cheats"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void Enable() override { m_enabled = true; }

    void Disable() override
    {
        if (m_settings.no_random_encounters && m_hooks != nullptr &&
            m_hooks->set_no_encounters != nullptr)
        {
            m_hooks->set_no_encounters(false);
        }
        m_enabled = false;
        m_restore_party_pending = false;
        m_max_zenny_pending = false;
    }

    void BindHooks(const machine::GameCheats* hooks) noexcept { m_hooks = hooks; }

    void SetSettings(const CheatSettings& settings) noexcept;

    [[nodiscard]] const CheatSettings& Settings() const noexcept { return m_settings; }

    void RequestRestoreParty() noexcept
    {
        m_restore_party_pending = true;
        m_enabled = true;
    }

    void RequestMaxZenny() noexcept
    {
        m_max_zenny_pending = true;
        m_enabled = true;
    }

    void BeforeFrame();

    void OnVBlank(const FeatureVBlankContext& ctx) override;

    void OnSettings(const engine::Settings& settings) override;

private:
    const machine::GameCheats* m_hooks = nullptr;
    CheatSettings m_settings{};
    bool m_enabled = false;
    bool m_restore_party_pending = false;
    bool m_max_zenny_pending = false;
};

[[nodiscard]] int NextCheatMultiplier(int current) noexcept;

} // namespace engine
