#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace psx
{

struct AudioStats
{
    float ring_fill_ms = 0.0F;
    float ring_fill_pct = 0.0F;
    float hardware_period_ms = 0.0F;
    float total_latency_ms = 0.0F;
    float drc_ratio = 1.0F;
    float spu_pull_us = 0.0F;
    std::uint32_t device_sample_rate = 0;
    std::uint32_t underruns = 0;
    std::uint32_t overflows = 0;
    std::uint32_t active_voices = 0;
};

using AudioTapFn = void (*)(const std::int16_t* samples, int frames, void* userdata);
using SpuWriteObserverFn = void (*)(std::uint32_t reg_offset, std::uint16_t value);
using SndSnapshotSizeFn = std::size_t (*)();
using SndCaptureSnapshotFn = int (*)(void* dst, std::size_t size);
using SndRestoreSnapshotFn = int (*)(const void* src, std::size_t size);

void InitAudio();
void InitSpu();
void PullSpuSamples(std::int16_t* dst, int frames);
void FlushSpuCdRing();
void SetAudioVolume(float volume);
void SetAudioMusicVolume(float volume);
void SetAudioSfxVolume(float volume);
void SetAudioLatencyTargetMs(int target_ms);
void SetAudioMuted(bool muted);
void SetAudioOutputMuted(bool muted);
[[nodiscard]] bool IsAudioOutputMuted();
void SetAudioPaused(bool paused);
[[nodiscard]] bool IsAudioPaused();
[[nodiscard]] AudioStats GetAudioStats();
[[nodiscard]] bool CaptureSpuSnapshot(std::vector<std::uint8_t>& spu_out);
[[nodiscard]] bool RestoreSpuSnapshot(std::span<const std::uint8_t> spu_in);
void SetSndSnapshotHooks(SndSnapshotSizeFn size_fn, SndCaptureSnapshotFn capture_fn,
                         SndRestoreSnapshotFn restore_fn) noexcept;
[[nodiscard]] bool CaptureSndSnapshot(std::vector<std::uint8_t>& out);
[[nodiscard]] bool ValidateSndSnapshot(std::span<const std::uint8_t> in) noexcept;
[[nodiscard]] bool RestoreSndSnapshot(std::span<const std::uint8_t> in);
void SetSpuWriteObserver(SpuWriteObserverFn observer);
void SetAudioTap(AudioTapFn tap, void* userdata);
void SetAudioDigestTap(AudioTapFn tap, void* userdata);
void PumpAudioVBlank(unsigned ff_substeps = 1U);
void ArmAudioSmoothRamp();
void ShutdownAudio();

class IAudio
{
public:
    virtual ~IAudio() = default;

    virtual void SetVolume(float volume) = 0;
    virtual void SetMusicVolume(float volume) = 0;
    virtual void SetSfxVolume(float volume) = 0;
    virtual void SetLatencyTargetMs(int target_ms) = 0;
    virtual void SetMuted(bool muted) = 0;
    virtual void SetOutputMuted(bool muted) = 0;
    virtual void SetPaused(bool paused) = 0;
    virtual void PumpVBlank(unsigned ff_substeps = 1U) = 0;
    virtual void ArmSmoothRamp() = 0;
    [[nodiscard]] virtual AudioStats GetStats() const = 0;
};

class CSDLAudio final : public IAudio
{
public:
    void SetVolume(float volume) override { psx::SetAudioVolume(volume); }

    void SetMusicVolume(float volume) override { psx::SetAudioMusicVolume(volume); }

    void SetSfxVolume(float volume) override { psx::SetAudioSfxVolume(volume); }

    void SetLatencyTargetMs(int target_ms) override { psx::SetAudioLatencyTargetMs(target_ms); }

    void SetMuted(bool muted) override { psx::SetAudioMuted(muted); }

    void SetOutputMuted(bool muted) override { psx::SetAudioOutputMuted(muted); }

    void SetPaused(bool paused) override { psx::SetAudioPaused(paused); }

    void PumpVBlank(unsigned ff_substeps = 1U) override { psx::PumpAudioVBlank(ff_substeps); }

    void ArmSmoothRamp() override { psx::ArmAudioSmoothRamp(); }

    [[nodiscard]] AudioStats GetStats() const override { return psx::GetAudioStats(); }
};

[[nodiscard]] inline IAudio& DefaultAudio() noexcept
{
    static CSDLAudio s_audio;
    return s_audio;
}

}
