#pragma once

#include "core/hash.h"
#include "core/raii.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <vector>

namespace engine
{

struct VBlankDigests
{
    std::uint64_t frame = 0;
    std::uint64_t ram = 0;
    std::uint64_t scratchpad = 0;
    std::uint64_t vram = 0;
    std::uint64_t spu_ram = 0;
    std::uint64_t audio_pcm = 0;
};

[[nodiscard]] inline VBlankDigests
ComputeVBlankDigests(std::uint64_t frame, std::span<const std::uint8_t> ram,
                     std::span<const std::uint8_t> scratchpad, std::span<const std::uint8_t> vram,
                     std::span<const std::uint8_t> spu_ram,
                     std::span<const std::int16_t> audio_pcm) noexcept
{
    const auto hash_or_zero = [](std::span<const std::uint8_t> data) noexcept -> std::uint64_t
    { return data.empty() ? 0ULL : core::Fnv1a64(data); };
    const std::span<const std::uint8_t> pcm_bytes =
        audio_pcm.empty()
            ? std::span<const std::uint8_t>{}
            : std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(audio_pcm.data()),
                                            audio_pcm.size_bytes());
    return VBlankDigests{
        .frame = frame,
        .ram = hash_or_zero(ram),
        .scratchpad = hash_or_zero(scratchpad),
        .vram = hash_or_zero(vram),
        .spu_ram = hash_or_zero(spu_ram),
        .audio_pcm = core::Fnv1a64(pcm_bytes),
    };
}

[[nodiscard]] inline std::string FormatDigestLine(const VBlankDigests& digests)
{
    return std::format("{}\t{:016x}\t{:016x}\t{:016x}\t{:016x}\t{:016x}\n", digests.frame,
                       digests.ram, digests.scratchpad, digests.vram, digests.spu_ram,
                       digests.audio_pcm);
}

class DigestLogger
{
public:
    DigestLogger() = default;
    ~DigestLogger();

    DigestLogger(const DigestLogger&) = delete;
    DigestLogger& operator=(const DigestLogger&) = delete;

    bool Open(const std::filesystem::path& file);
    void RecordVBlank(std::uint64_t frame);
    void Close();

    [[nodiscard]] bool IsOpen() const noexcept { return static_cast<bool>(m_log); }

private:
    static void OnAudioTap(const std::int16_t* samples, int frames, void* userdata);
    void AccumulateAudio(const std::int16_t* samples, int frames) noexcept;

    core::UniqueFile m_log;
    std::vector<std::uint8_t> m_vram_buf;
    std::uint64_t m_audio_hash = core::kFnv1a64OffsetBasis;
};

}
