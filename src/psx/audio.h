#pragma once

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
void SetSpuWriteObserver(SpuWriteObserverFn observer);
void SetAudioTap(AudioTapFn tap, void* userdata);
void SetAudioDigestTap(AudioTapFn tap, void* userdata);
void PumpAudioVBlank(unsigned ff_substeps = 1U);
void ArmAudioSmoothRamp();
void ShutdownAudio();

}
