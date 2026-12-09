#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace core
{

enum class VideoStandard : std::uint8_t
{
    Ntsc,
    Pal,
};

// PS1 progressive NTSC refresh: 53,693,175 / (263 * 3412.5) = 59.826 Hz (29913 / 500).
inline constexpr std::int64_t kNtscTickNum = 29913;
inline constexpr std::int64_t kNtscTickDen = 500;
inline constexpr std::int64_t kPalTickNum = 50;
inline constexpr std::int64_t kPalTickDen = 1;

struct TickRate
{
    std::int64_t num = kNtscTickNum;
    std::int64_t den = kNtscTickDen;

    constexpr bool operator==(const TickRate&) const = default;
};

struct SpeedRatio
{
    std::int64_t num = 1;
    std::int64_t den = 1;

    constexpr bool operator==(const SpeedRatio&) const = default;
};

struct StepPlan
{
    std::uint32_t vblanks = 0;
    double alpha = 0.0;
    std::int64_t time_to_next_tick_ns = 0;
    bool clamped = false;
};

[[nodiscard]] constexpr TickRate TickRateFor(VideoStandard standard) noexcept
{
    return standard == VideoStandard::Pal ? TickRate{kPalTickNum, kPalTickDen}
                                          : TickRate{kNtscTickNum, kNtscTickDen};
}

class FrameClock
{
public:
    static constexpr std::int64_t kNsPerSecond = 1'000'000'000;
    static constexpr std::int64_t kDefaultMaxFrameDtNs = 250'000'000;
    static constexpr std::uint32_t kDefaultMaxCatchupTicks = 8;
    static constexpr double kMinSpeedScale = 0.05;
    static constexpr double kMaxSpeedScale = 16.0;

    explicit FrameClock(VideoStandard standard = VideoStandard::Ntsc) noexcept;
    explicit FrameClock(TickRate rate) noexcept;

    void SetVideoStandard(VideoStandard standard) noexcept;
    void SetTickRate(TickRate rate) noexcept;
    void SetSpeedScale(double scale) noexcept;
    void SetSpeedRatio(std::int64_t num, std::int64_t den) noexcept;
    void SetPaused(bool paused) noexcept;
    void RequestSingleStep() noexcept;
    void SetMaxFrameDtNs(std::int64_t max_frame_dt_ns) noexcept;
    void SetMaxCatchupTicks(std::uint32_t max_catchup_ticks) noexcept;
    void Reset() noexcept;

    [[nodiscard]] StepPlan Advance(std::int64_t host_dt_ns) noexcept;

    [[nodiscard]] TickRate Rate() const noexcept { return m_rate; }

    [[nodiscard]] SpeedRatio Speed() const noexcept { return m_speed; }

    [[nodiscard]] double SpeedScale() const noexcept;

    [[nodiscard]] bool IsPaused() const noexcept { return m_paused; }

    [[nodiscard]] std::int64_t MaxFrameDtNs() const noexcept { return m_max_frame_dt_ns; }

    [[nodiscard]] std::uint32_t MaxCatchupTicks() const noexcept { return m_max_catchup_ticks; }

    [[nodiscard]] std::uint64_t TotalVBlanks() const noexcept { return m_total_vblanks; }

    [[nodiscard]] std::int64_t VBlankDurationNs() const noexcept;
    [[nodiscard]] double Alpha() const noexcept;

private:
    void UpdateEffectiveRate() noexcept;
    [[nodiscard]] std::int64_t TimeToNextTickNs() const noexcept;

    TickRate m_rate{};
    SpeedRatio m_speed{};
    std::int64_t m_eff_num = kNtscTickNum;
    std::int64_t m_period_units = kNsPerSecond * kNtscTickDen;
    std::int64_t m_accum = 0;
    std::int64_t m_max_frame_dt_ns = kDefaultMaxFrameDtNs;
    std::uint32_t m_max_catchup_ticks = kDefaultMaxCatchupTicks;
    std::uint32_t m_pending_single_steps = 0;
    std::uint64_t m_total_vblanks = 0;
    bool m_paused = false;
};

struct VBlankAnchor
{
    std::string event;
    std::int64_t offset = 0;
};

[[nodiscard]] bool ParseVBlankAnchor(std::string_view text, VBlankAnchor& out);
[[nodiscard]] std::vector<VBlankAnchor> ParseAnchorList(std::string_view list);
[[nodiscard]] std::string FormatAnchorPath(std::string_view pattern, const VBlankAnchor& anchor);

struct DisplayEdgeTracker
{
    static constexpr std::int64_t kOffDebounce = 2;
    std::int64_t off_run = 0;
    std::vector<std::int64_t> edges;

    void Note(std::int64_t vblank, bool display_on);
    [[nodiscard]] std::optional<std::int64_t> Resolve(std::string_view event) const noexcept;
};

} // namespace core
