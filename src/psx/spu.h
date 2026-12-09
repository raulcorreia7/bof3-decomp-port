#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace psx
{

inline constexpr std::size_t kSpuRamSize = 512U * 1024U;
inline constexpr std::size_t kSpuNumVoices = 24U;
inline constexpr std::uint32_t kSpuSampleRate = 44100U;
inline constexpr std::size_t kSpuRegHalfwords = 0x100U;
inline constexpr std::size_t kSpuRegBytes = kSpuRegHalfwords * sizeof(std::uint16_t);

using SpuCdPullFn = std::size_t (*)(std::int16_t* out, std::size_t frames);
using SpuWriteObserver = void (*)(std::uint32_t reg_offset, std::uint16_t value, void* user);

enum class AdsrPhase : std::uint8_t
{
    Attack = 0,
    Decay = 1,
    Sustain = 2,
    Release = 3,
    Off = 4,
};

struct VolumeSweep
{
    std::int16_t current = 0;
    std::int64_t wait = 0;
};

struct alignas(64) SpuVoice
{
    std::uint32_t cur_addr = 0U;
    std::uint32_t repeat_addr = 0U;
    std::uint32_t counter = 0U;
    std::int32_t env_level = 0;
    std::int64_t env_wait = 0;
    VolumeSweep vol_l{};
    VolumeSweep vol_r{};
    std::array<std::int16_t, 28> samples{};
    std::array<std::int16_t, 4> history{};
    std::int16_t adpcm_prev1 = 0;
    std::int16_t adpcm_prev2 = 0;
    std::uint8_t block_flags = 0U;
    std::uint8_t pushed = 0U;
    AdsrPhase env_phase = AdsrPhase::Off;
    bool loop_addr_written = false;
    bool ended = false;
    bool key_off_pending = false;
};

struct SpuReverbState
{
    std::uint32_t cursor = 0U;
    std::array<std::array<std::array<std::int16_t, 64>, 2>, 2> input_half{};
    std::array<std::array<std::int16_t, 64>, 2> output_ring{};
    std::array<std::uint32_t, 2> output_ticks{};
};

class Spu
{
public:
    Spu() = default;

    void Init();
    void Reset(bool hot);
    void BindExternalRegs(std::uint16_t* regs);

    void WriteReg(std::uint32_t reg_offset, std::uint16_t value);
    [[nodiscard]] std::uint16_t ReadReg(std::uint32_t reg_offset) const;

    void SetTransferAddr(std::uint32_t addr);

    [[nodiscard]] std::uint32_t GetTransferAddr() const { return m_transfer_addr; }

    void FifoWrite(std::uint16_t word);
    void FifoWriteBulk(const std::uint8_t* src, std::uint32_t size);
    void MemRead(std::uint32_t offset, void* dst, std::uint32_t size) const;
    void MemWrite(std::uint32_t offset, const void* src, std::uint32_t size);

    void PullSamples(std::int16_t* out, int frames, SpuCdPullFn cd_pull);

    void SetMusicVolume(float volume) noexcept;
    void SetSfxVolume(float volume) noexcept;
    void SetMusicVoiceMask(std::uint32_t mask) noexcept;
    void MarkNextKeyOnMusic(std::size_t voice) noexcept;

    [[nodiscard]] std::uint8_t* Ram() { return m_ram.data(); }

    [[nodiscard]] const std::uint8_t* Ram() const { return m_ram.data(); }

    [[nodiscard]] std::uint32_t ActiveVoiceCount() const;

    [[nodiscard]] bool Initialized() const { return m_initialized; }

    [[nodiscard]] static std::size_t SnapshotSize();
    [[nodiscard]] bool CaptureSnapshot(void* dst, std::size_t size) const;
    [[nodiscard]] bool RestoreSnapshot(const void* src, std::size_t size);

private:
    void SetRegRaw(std::size_t index, std::uint16_t value);
    void SyncExternalRegs() const;
    void WriteVoiceReg(std::size_t voice, std::size_t field, std::size_t idx, std::uint16_t value);
    void WriteControlReg(std::size_t idx, std::uint16_t value);
    void ApplyVoiceMask(std::size_t base_v, std::size_t count, std::uint16_t value, bool key_on);
    void KeyOnVoice(std::size_t voice);
    void KeyOffVoice(std::size_t voice);
    void DecodeBlock(std::size_t voice);
    void NextBlock(std::size_t voice);
    void RebuildVoiceWindow(std::size_t voice) noexcept;
    void StepEnvelopeSlow(std::size_t voice);
    void AdvanceNoiseSilent(int block);
    [[nodiscard]] std::int16_t StepNoise();
    [[nodiscard]] std::uint32_t ReverbBase() const;
    struct ReverbBlockParams;
    [[nodiscard]] ReverbBlockParams BuildReverbBlockParams() const noexcept;
    [[nodiscard]] std::int16_t ReverbNetwork(int ch, std::int32_t input,
                                             const ReverbBlockParams& rp);
    [[nodiscard]] std::int32_t ReverbDownsample(int ch, std::uint32_t centre) const;
    [[nodiscard]] std::int32_t ReverbUpsample(int ch, bool on_output_frame) const;
    [[nodiscard]] std::pair<std::int32_t, std::int32_t>
    ReverbTick(std::int32_t in_left, std::int32_t in_right, const ReverbBlockParams& rp);
    void RenderBlock(std::int16_t* out, int block, SpuCdPullFn cd_pull);
    struct VoiceBlockCtx;
    struct VoiceBlockParams;
    [[nodiscard]] VoiceBlockParams BuildVoiceBlockParams(std::size_t voice) const noexcept;
    template <bool ReverbSend>
    void RenderSimpleVoiceChunk(std::size_t voice, int start, int count, const VoiceBlockCtx& ctx,
                                std::int32_t vl_cur, std::int32_t vr_cur, std::uint32_t step);
    [[nodiscard]] bool AdvanceToReadyBlock(std::size_t voice);
    [[nodiscard]] std::int64_t StationarySustainCycles(std::size_t voice) const noexcept;
    void EmitSimpleVoiceRun(std::size_t voice, int start, int run, const VoiceBlockCtx& ctx,
                            std::int32_t vl_cur, std::int32_t vr_cur, std::uint32_t step);
    [[nodiscard]] bool StepSimpleVoiceEnvelope(std::size_t voice, int run,
                                               std::int64_t& stuck_cycles);
    void RenderSimpleVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx,
                                const VoiceBlockParams& p);
    template <bool SimpleVoice>
    [[nodiscard]] bool RenderVoiceFrame(std::size_t voice, int i, const VoiceBlockCtx& ctx,
                                        const VoiceBlockParams& p);
    template <bool SimpleVoice>
    void RenderVoiceBlockImpl(std::size_t voice, int block, const VoiceBlockCtx& ctx);
    void RenderVoiceBlock(std::size_t voice, int block, const VoiceBlockCtx& ctx);
    void RenderActiveVoices(int block, std::int32_t* dry_l, std::int32_t* dry_r,
                            std::int32_t* rev_l, std::int32_t* rev_r, std::int16_t* cap_v1,
                            std::int16_t* cap_v3);
    struct MixBlockParams;
    [[nodiscard]] MixBlockParams BuildMixBlockParams() const noexcept;
    void FillNoiseBuffer(int block, std::uint32_t noise_mask, std::int16_t* noise_buf);
    void MixOneFrame(std::int16_t* out, std::size_t idx, const MixBlockParams& p,
                     const ReverbBlockParams& rp, std::int32_t dl, std::int32_t dr, std::int32_t rl,
                     std::int32_t rr, std::int16_t cd_l, std::int16_t cd_r, std::int16_t cap_v1,
                     std::int16_t cap_v3);
    void MixBlockOutput(std::int16_t* out, int block, const std::int32_t* dry_l,
                        const std::int32_t* dry_r, const std::int32_t* rev_l,
                        const std::int32_t* rev_r, const std::int16_t* cd_pcm,
                        const std::int16_t* cap_v1, const std::int16_t* cap_v3);
    void WriteCapture(std::uint32_t idx, std::int16_t value);

    alignas(64) std::array<std::uint8_t, kSpuRamSize> m_ram{};
    alignas(64) std::array<SpuVoice, kSpuNumVoices> m_voices{};
    alignas(64) std::array<std::array<std::int16_t, 32>, kSpuNumVoices> m_voice_window{};
    std::array<std::uint16_t, kSpuRegHalfwords> m_regs{};
    std::uint16_t* m_external_regs = nullptr;
    std::uint32_t m_active_mask = 0U;
    std::uint32_t m_transfer_addr = 0U;
    std::uint32_t m_ticks = 0U;
    std::uint16_t m_capture_pos = 0U;
    std::int16_t m_noise_level = 1;
    std::int32_t m_noise_timer = 0;
    VolumeSweep m_main_vol_l{};
    VolumeSweep m_main_vol_r{};
    SpuReverbState m_reverb{};
    std::int32_t m_music_gain_q8 = 256;
    std::int32_t m_sfx_gain_q8 = 256;
    std::uint32_t m_music_voice_mask = 0U;
    std::uint32_t m_next_keyon_music_mask = 0U;
    bool m_initialized = false;
};

Spu& GlobalSpu();
void SetGlobalSpuWriteObserver(SpuWriteObserver observer, void* user = nullptr);

}
