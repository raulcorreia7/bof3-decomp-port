#include "engine/cheats.h"

#include "core/math.h"
#include "engine/features.h"
#include "engine/options.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace engine
{

int ClampCheatMultiplier(int value) noexcept
{
    return core::Clamp(value, kMinCheatMultiplier, kMaxCheatMultiplier);
}

std::uint16_t TurboConfirm::Apply(std::uint16_t port1, bool enabled, std::int64_t frame,
                                  std::uint16_t confirm_bit) noexcept
{
    if (!enabled || (port1 & confirm_bit) == 0U)
    {
        Reset();
        return port1;
    }
    if (frame != last_frame)
    {
        last_frame = frame;
        if (held_frames < std::numeric_limits<std::uint32_t>::max())
        {
            ++held_frames;
        }
    }
    if (held_frames <= kTurboConfirmDelayFrames)
    {
        return port1;
    }
    if (((held_frames - kTurboConfirmDelayFrames) & 1U) != 0U)
    {
        return static_cast<std::uint16_t>(port1 & static_cast<std::uint16_t>(~confirm_bit));
    }
    return port1;
}

CCheats::CCheats(const machine::GameCheats* hooks) noexcept : m_hooks(hooks) {}

void CCheats::SetSettings(const CheatSettings& settings) noexcept
{
    const bool was_no_enc = m_settings.no_random_encounters;
    m_settings.no_random_encounters = settings.no_random_encounters;
    m_settings.exp_multiplier = ClampCheatMultiplier(settings.exp_multiplier);
    m_settings.zenny_multiplier = ClampCheatMultiplier(settings.zenny_multiplier);
    m_settings.drop_rate_multiplier = ClampCheatMultiplier(settings.drop_rate_multiplier);
    if (was_no_enc && !m_settings.no_random_encounters && m_hooks != nullptr &&
        m_hooks->set_no_encounters != nullptr)
    {
        m_hooks->set_no_encounters(false);
    }
    m_enabled = !(m_settings == CheatSettings{}) || m_restore_party_pending || m_max_zenny_pending;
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
    if (m_settings == CheatSettings{})
    {
        m_enabled = false;
    }
}

void CCheats::OnVBlank(const FeatureVBlankContext& ctx)
{
    if (ctx.before_step)
    {
        BeforeFrame();
    }
}

void CCheats::OnSettings(const engine::Settings& settings)
{
    SetSettings(settings.cheats);
}

int NextCheatMultiplier(int current) noexcept
{
    constexpr std::array<int, 4> kSteps = {1, 2, 4, 8};
    for (std::size_t i = 0U; i < kSteps.size(); ++i)
    {
        if (kSteps[i] == current)
        {
            return kSteps[(i + 1U) % kSteps.size()];
        }
    }
    return 1;
}

} // namespace engine
