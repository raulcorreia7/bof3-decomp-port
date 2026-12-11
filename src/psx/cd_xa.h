#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace psx
{

inline constexpr int kXaUnityVolume = 128;

struct XaVolume
{
    int left_to_left = kXaUnityVolume;
    int left_to_right = 0;
    int right_to_right = kXaUnityVolume;
    int right_to_left = 0;
};

class XaDecoder
{
public:
    static constexpr std::size_t kRingCapacity = 32768U;
    static constexpr std::size_t kHalfBandTaps = 14U;
    static constexpr std::size_t kPolyTaps = 12U;

    void Reset();
    void FlushStream();
    void DecodeSector(const std::uint8_t* raw_sector);
    void SetVolume(const XaVolume& volume);
    void SetMute(bool mute);
    std::size_t PullSamples(std::int16_t* out, std::size_t num_frames);

    [[nodiscard]] static std::size_t SnapshotSize() noexcept;
    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> data);

    [[nodiscard]] std::size_t BufferedFrames37k() const { return m_ring_count; }

private:
    struct History
    {
        int newer = 0;
        int older = 0;
    };

    using Frame = std::array<std::int16_t, 2>;

    void PushFrame37k(Frame frame);
    [[nodiscard]] Frame PopFrame37k();
    [[nodiscard]] Frame FilterHalfBandOdd() const;
    void PushFrame(Frame frame, bool half_rate);
    void DecodeStereo(const std::uint8_t* user, bool eight_bit, bool half_rate);
    void DecodeMono(const std::uint8_t* user, bool eight_bit, bool half_rate);
    [[nodiscard]] bool AdvancePolyWindow();
    [[nodiscard]] Frame ApplyPolyphase() const;
    [[nodiscard]] Frame MixSample(Frame sample);
    void StepVolumeRamp();

    std::array<Frame, kRingCapacity> m_ring{};
    std::size_t m_ring_read = 0U;
    std::size_t m_ring_count = 0U;
    std::array<History, 2> m_history{};
    std::array<Frame, kHalfBandTaps * 2U> m_half_window{};
    std::size_t m_half_pos = 0U;
    std::array<Frame, kPolyTaps * 2U> m_poly_window{};
    std::size_t m_poly_pos = 0U;
    std::size_t m_poly_phase = 0U;
    bool m_poly_primed = false;

    XaVolume m_target_vol{};
    std::array<float, 4> m_cur_vol = {
        static_cast<float>(kXaUnityVolume),
        0.0F,
        static_cast<float>(kXaUnityVolume),
        0.0F,
    };
    std::array<int, 4> m_cur_vol_i = {
        kXaUnityVolume,
        0,
        kXaUnityVolume,
        0,
    };
    std::array<float, 4> m_vol_step{};
    std::size_t m_vol_ramp_rem = 0U;
    bool m_muted = false;

    Frame m_last_out{};
    Frame m_decay_anchor{};
    std::size_t m_decay_rem = 0U;
    bool m_had_audio = false;
};

void XaReset();
void XaPlay(const std::uint8_t* raw_sector);
void XaSetVolume(const XaVolume& volume);
void XaSetMute(bool mute);
std::size_t XaPullSamples(std::int16_t* out, std::size_t num_frames);

}
