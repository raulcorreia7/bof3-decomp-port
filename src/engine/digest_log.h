#pragma once

#include "psx/address_space.h"
#include "psx/arena.h"

#include "core/endian.h"
#include "core/hash.h"
#include "core/raii.h"
#include "engine/images.h"
#include "platform/platform.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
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

[[nodiscard]] inline std::uint32_t
CanonicalizeScratchPointerSlot(const std::uint8_t* slot,
                               std::span<const StateRegion> resident_state) noexcept
{
    constexpr std::uint32_t kResidentPointerTagBase = 0x90000000U;
    constexpr std::uint32_t kResidentIdxShift = 20U;
    constexpr std::uint32_t kResidentIdxMask = 0xFFU;
    constexpr std::uint32_t kResidentOffMask = 0xFFFFFU;

    std::uintptr_t val = 0U;
    std::memcpy(&val, slot, sizeof(val));
    if (val == 0U)
    {
        return 0U;
    }
    if (const std::uint32_t guest = psx::GuestAddress(reinterpret_cast<const void*>(val));
        guest != 0U)
    {
        return guest;
    }
    for (std::size_t i = 0; i < resident_state.size(); ++i)
    {
        const StateRegion& region = resident_state[i];
        const void* const ptr = region.ResolvedPtr();
        const std::size_t size = region.ResolvedSize();
        const auto base = reinterpret_cast<std::uintptr_t>(ptr);
        if (ptr != nullptr && val >= base && (val - base) < size)
        {
            const auto off = static_cast<std::uint32_t>(val - base) & kResidentOffMask;
            const auto idx = static_cast<std::uint32_t>(i) & kResidentIdxMask;
            return kResidentPointerTagBase | (idx << kResidentIdxShift) | off;
        }
    }
    if (const std::uint32_t packed = psx::PackableGuestAddress(reinterpret_cast<const void*>(val));
        packed != 0U)
    {
        return packed;
    }
    return core::ReadLe32(slot);
}

[[nodiscard]] inline std::span<const std::uint8_t>
CanonicalScratchpadView(const psx::MemoryArenas& arenas,
                        std::span<const StateRegion> resident_state,
                        std::span<std::uint8_t> scratch_buf) noexcept
{
    constexpr std::size_t kScratchCellsBytes = 0x10U;
    constexpr std::size_t kScratchVectorsBytes = 0x30U;
    constexpr std::size_t kScratchTailBytes = 0x3B8U;
    constexpr std::size_t kScratchHostAreaLoadOff = 0x10U;
#if CORE_PTR32
    constexpr std::size_t kScratchHostVecOff = 0x14U;
    constexpr std::size_t kScratchHostSelfOff = 0x44U;
    constexpr std::size_t kScratchHostTailOff = 0x48U;
#else
    constexpr std::size_t kScratchHostVecOff = 0x18U;
    constexpr std::size_t kScratchHostSelfOff = 0x48U;
    constexpr std::size_t kScratchHostTailOff = 0x50U;
#endif
    constexpr std::size_t kScratchPs1AreaLoadOff = 0x10U;
    constexpr std::size_t kScratchPs1VecOff = 0x14U;
    constexpr std::size_t kScratchPs1SelfOff = 0x44U;
    constexpr std::size_t kScratchPs1TailOff = 0x48U;

    const std::span<const std::uint8_t> ext = arenas.ExternalScratchpad();
    if (ext.empty() || scratch_buf.size() < psx::kArenaScratchpadBytes)
    {
        return arenas.Scratchpad();
    }
    std::uint8_t* const out = scratch_buf.data();
    std::memcpy(out, ext.data(), kScratchCellsBytes);
    core::WriteInt<std::uint32_t, false>(
        out + kScratchPs1AreaLoadOff,
        CanonicalizeScratchPointerSlot(ext.data() + kScratchHostAreaLoadOff, resident_state));
    std::memcpy(out + kScratchPs1VecOff, ext.data() + kScratchHostVecOff, kScratchVectorsBytes);
    core::WriteInt<std::uint32_t, false>(
        out + kScratchPs1SelfOff,
        CanonicalizeScratchPointerSlot(ext.data() + kScratchHostSelfOff, resident_state));
    std::memcpy(out + kScratchPs1TailOff, ext.data() + kScratchHostTailOff, kScratchTailBytes);
    return scratch_buf.first(psx::kArenaScratchpadBytes);
}

class DigestLogger
{
public:
    DigestLogger() = default;
    ~DigestLogger();

    DigestLogger(const DigestLogger&) = delete;
    DigestLogger& operator=(const DigestLogger&) = delete;

    bool Open(const std::filesystem::path& file, std::span<const StateRegion> resident_state = {});
    void RecordVBlank(std::uint64_t frame);
    void Close();

    [[nodiscard]] bool IsOpen() const noexcept { return static_cast<bool>(m_log); }

private:
    static void OnAudioTap(const std::int16_t* samples, int frames, void* userdata);
    void AccumulateAudio(const std::int16_t* samples, int frames) noexcept;

    core::UniqueFile m_log;
    std::span<const StateRegion> m_resident_state{};
    std::vector<std::uint8_t> m_vram_buf;
    std::uint64_t m_audio_hash = core::kFnv1a64OffsetBasis;
};

}
