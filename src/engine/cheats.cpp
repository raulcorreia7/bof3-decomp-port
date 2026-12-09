#include "engine/cheats.h"

#include <algorithm>
#include <cstdint>

namespace engine
{

int ClampCheatMultiplier(int value) noexcept
{
    return std::clamp(value, kMinCheatMultiplier, kMaxCheatMultiplier);
}

std::uint16_t ApplyTurboConfirmBit(std::uint16_t port1, bool turbo_enabled, std::int64_t game_frame,
                                   std::uint16_t confirm_bit) noexcept
{
    if (!turbo_enabled || (port1 & confirm_bit) == 0U)
    {
        return port1;
    }
    if ((game_frame & 1) != 0)
    {
        return static_cast<std::uint16_t>(port1 & static_cast<std::uint16_t>(~confirm_bit));
    }
    return port1;
}

CCheats::CCheats(const GameCheats* hooks) noexcept : m_hooks(hooks) {}

void CCheats::SetSettings(const CheatSettings& settings) noexcept
{
    m_settings.no_random_encounters = settings.no_random_encounters;
    m_settings.exp_multiplier = ClampCheatMultiplier(settings.exp_multiplier);
    m_settings.zenny_multiplier = ClampCheatMultiplier(settings.zenny_multiplier);
    m_settings.drop_rate_multiplier = ClampCheatMultiplier(settings.drop_rate_multiplier);
}

void CCheats::BeforeFrame()
{
    if (m_hooks == nullptr)
    {
        m_restore_party_pending = false;
        m_max_zenny_pending = false;
        return;
    }
    if (m_hooks->set_no_encounters != nullptr)
    {
        m_hooks->set_no_encounters(m_settings.no_random_encounters);
    }
    if (m_restore_party_pending)
    {
        m_restore_party_pending = false;
        if (m_hooks->restore_party_hp_ap != nullptr)
        {
            m_hooks->restore_party_hp_ap();
        }
    }
    if (m_max_zenny_pending)
    {
        m_max_zenny_pending = false;
        if (m_hooks->grant_max_zenny != nullptr)
        {
            m_hooks->grant_max_zenny();
        }
    }
    if (m_hooks->apply_multipliers != nullptr &&
        (m_settings.exp_multiplier > 1 || m_settings.zenny_multiplier > 1 ||
         m_settings.drop_rate_multiplier > 1))
    {
        m_hooks->apply_multipliers(m_settings.exp_multiplier, m_settings.zenny_multiplier,
                                   m_settings.drop_rate_multiplier);
    }
}

} // namespace engine
