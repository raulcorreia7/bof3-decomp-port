#include "engine/digest_log.h"

#include "psx/arena.h"
#include "psx/audio.h"
#include "psx/spu.h"
#include "psx/video.h"

#include "core/fs.h"
#include "core/hash.h"
#include "core/log.h"
#include "engine/images.h"

#include <array>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <span>
#include <system_error>

namespace engine
{
namespace
{
constexpr std::size_t kStereoChannels = 2U;

std::uint64_t HashDomainOrZero(std::span<const std::uint8_t> data) noexcept
{
    return data.empty() ? 0ULL : core::Fnv1a64(data);
}
} // namespace

DigestLogger::~DigestLogger()
{
    Close();
}

void DigestLogger::OnAudioTap(const std::int16_t* samples, int frames, void* userdata)
{
    if (auto* self = static_cast<DigestLogger*>(userdata))
    {
        self->AccumulateAudio(samples, frames);
    }
}

void DigestLogger::AccumulateAudio(const std::int16_t* samples, int frames) noexcept
{
    if (samples == nullptr || frames <= 0)
    {
        return;
    }
    const std::size_t byte_count =
        static_cast<std::size_t>(frames) * kStereoChannels * sizeof(std::int16_t);
    m_audio_hash = core::Fnv1a64Update(
        m_audio_hash, {reinterpret_cast<const std::uint8_t*>(samples), byte_count});
}

bool DigestLogger::Open(const std::filesystem::path& file,
                        std::span<const StateRegion> resident_state)
{
    Close();
    if (const auto parent = file.parent_path(); !parent.empty())
    {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
    }
    m_log.reset(core::OpenFile(file, "w"));
    if (!m_log)
    {
        core::Log::Error("digest", "cannot write the digest log \"{}\"", file.string());
        return false;
    }
    m_resident_state = resident_state;
    std::fputs("vblank\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\tdisplay\n", m_log.get());
    m_vram_buf.resize(psx::kCanonicalVramBytes);
    m_audio_hash = core::kFnv1a64OffsetBasis;
    psx::InitSpu();
    psx::SetAudioDigestTap(&DigestLogger::OnAudioTap, this);
    return true;
}

void DigestLogger::RecordVBlank(std::uint64_t frame)
{
    if (!m_log)
    {
        return;
    }
    const psx::MemoryArenas* arenas = psx::ActiveArenas();
    const std::span<const std::uint8_t> ram(arenas->Resolve(psx::kArenaRangeBase),
                                            psx::kArenaTotalBytes);
    std::array<std::uint8_t, psx::kArenaScratchpadBytes> sp_buf{};
    const std::span<const std::uint8_t> scratchpad =
        CanonicalScratchpadView(*arenas, m_resident_state, sp_buf);
    const bool vram_ok = psx::ReadCanonicalVram16(m_vram_buf);
    const std::span<const std::uint8_t> vram =
        vram_ok ? std::span<const std::uint8_t>(m_vram_buf) : std::span<const std::uint8_t>{};
    const std::span<const std::uint8_t> spu_ram(psx::GlobalSpu().Ram(), psx::kSpuRamSize);

    const std::uint64_t ram_hash = HashDomainOrZero(ram);
    const std::uint64_t sp_hash = HashDomainOrZero(scratchpad);
    const std::uint64_t vram_hash = HashDomainOrZero(vram);
    const std::uint64_t spu_hash = HashDomainOrZero(spu_ram);
    const std::uint64_t audio_hash = m_audio_hash;
    m_audio_hash = core::kFnv1a64OffsetBasis;

    std::fprintf(m_log.get(),
                 "%" PRIu64 "\t%016" PRIx64 "\t%016" PRIx64 "\t%016" PRIx64 "\t%016" PRIx64
                 "\t%016" PRIx64 "\t%d\n",
                 frame, ram_hash, sp_hash, vram_hash, spu_hash, audio_hash,
                 psx::GetVideoStats().display_on ? 1 : 0);
}

void DigestLogger::Close()
{
    psx::SetAudioDigestTap(nullptr, nullptr);
    m_resident_state = {};
    m_audio_hash = core::kFnv1a64OffsetBasis;
    m_vram_buf.clear();
    if (m_log)
    {
        std::fflush(m_log.get());
        m_log.reset();
    }
}

}
