#include "engine/cheats.h"

#include "engine/features.h"
#include "engine/options.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

namespace engine
{

int ClampCheatMultiplier(int value) noexcept
{
    return std::clamp(value, kMinCheatMultiplier, kMaxCheatMultiplier);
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

namespace
{
constexpr std::array<CheatActionSpec, 6> kCheatActions = {{
    {"cheats.no_random_encounters", "Toggle No Random Encounters"},
    {"cheats.restore_party", "Restore Party HP / AP"},
    {"cheats.max_zenny", "Max Zenny"},
    {"cheats.cycle_exp_multiplier", "Cycle EXP Multiplier"},
    {"cheats.cycle_zenny_multiplier", "Cycle Zenny Multiplier"},
    {"cheats.cycle_drop_rate_multiplier", "Cycle Drop Rate Multiplier"},
}};

int NextMultiplier(int current) noexcept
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

bool ApplyMultiplierCycle(std::string_view id, CheatSettings& current) noexcept
{
    if (id == "cheats.cycle_exp_multiplier")
    {
        current.exp_multiplier = NextMultiplier(current.exp_multiplier);
        return true;
    }
    if (id == "cheats.cycle_zenny_multiplier")
    {
        current.zenny_multiplier = NextMultiplier(current.zenny_multiplier);
        return true;
    }
    if (id == "cheats.cycle_drop_rate_multiplier")
    {
        current.drop_rate_multiplier = NextMultiplier(current.drop_rate_multiplier);
        return true;
    }
    return false;
}
} // namespace

std::span<const CheatActionSpec> CheatActions() noexcept
{
    return kCheatActions;
}

const CheatActionSpec* FindCheatAction(std::string_view id) noexcept
{
    for (const CheatActionSpec& spec : kCheatActions)
    {
        if (spec.id == id)
        {
            return &spec;
        }
    }
    return nullptr;
}

bool InvokeCheatAction(std::string_view id, CCheats* cheats, Settings* settings) noexcept
{
    if (cheats == nullptr || !cheats->IsEnabled())
    {
        return false;
    }
    if (id == "cheats.restore_party")
    {
        cheats->RequestRestoreParty();
        return true;
    }
    if (id == "cheats.max_zenny")
    {
        cheats->RequestMaxZenny();
        return true;
    }
    CheatSettings updated = settings != nullptr ? settings->cheats : cheats->Settings();
    bool changed = false;
    if (id == "cheats.no_random_encounters")
    {
        updated.no_random_encounters = !updated.no_random_encounters;
        changed = true;
    }
    else
    {
        changed = ApplyMultiplierCycle(id, updated);
    }
    if (!changed)
    {
        return false;
    }
    cheats->SetSettings(updated);
    if (settings != nullptr)
    {
        settings->cheats = cheats->Settings();
    }
    return true;
}

} // namespace engine
