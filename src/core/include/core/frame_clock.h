#pragma once

#include <cstdint>

namespace bof3 {

enum class VideoStandard : std::uint8_t {
    Ntsc,
    Pal,
};

struct TickRate {
    std::int64_t num = 60000;
    std::int64_t den = 1001;

    constexpr bool operator==(const TickRate&) const = default;
};

struct SpeedRatio {
    std::int64_t num = 1;
    std::int64_t den = 1;

    constexpr bool operator==(const SpeedRatio&) const = default;
};

struct StepPlan {
    std::uint32_t vblanks = 0;
    double alpha = 0.0;
    std::int64_t time_to_next_tick_ns = 0;
    bool clamped = false;
};

[[nodiscard]] constexpr TickRate TickRateFor(VideoStandard standard) noexcept {
    return standard == VideoStandard::Pal ? TickRate{50, 1} : TickRate{60000, 1001};
}

class FrameClock {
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

    [[nodiscard]] TickRate Rate() const noexcept { return rate_; }

    [[nodiscard]] SpeedRatio Speed() const noexcept { return speed_; }

    [[nodiscard]] double SpeedScale() const noexcept;

    [[nodiscard]] bool IsPaused() const noexcept { return paused_; }

    [[nodiscard]] std::int64_t MaxFrameDtNs() const noexcept { return max_frame_dt_ns_; }

    [[nodiscard]] std::uint32_t MaxCatchupTicks() const noexcept { return max_catchup_ticks_; }

    [[nodiscard]] std::uint64_t TotalVBlanks() const noexcept { return total_vblanks_; }

    [[nodiscard]] std::int64_t VBlankDurationNs() const noexcept;
    [[nodiscard]] double Alpha() const noexcept;

private:
    void UpdateEffectiveRate() noexcept;
    [[nodiscard]] std::int64_t TimeToNextTickNs() const noexcept;

    TickRate rate_{};
    SpeedRatio speed_{};
    std::int64_t eff_num_ = 60000;
    std::int64_t period_units_ = 1'001'000'000'000LL;
    std::int64_t accum_ = 0;
    std::int64_t max_frame_dt_ns_ = kDefaultMaxFrameDtNs;
    std::uint32_t max_catchup_ticks_ = kDefaultMaxCatchupTicks;
    std::uint32_t pending_single_steps_ = 0;
    std::uint64_t total_vblanks_ = 0;
    bool paused_ = false;
};

}  // namespace bof3
