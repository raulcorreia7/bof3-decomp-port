#include "engine/digest_log.h"

#include "psx/arena.h"
#include "psx/spu.h"
#include "psx/video.h"

#include "core/fs.h"
#include "core/log.h"
#include "frontend/video_sdl3.h"

#include <array>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <span>
#include <system_error>

namespace engine
{

DigestLogger::~DigestLogger()
{
    Close();
}

bool DigestLogger::Open(const std::filesystem::path& file)
{
    Close();
    if (const auto parent = file.parent_path(); !parent.empty())
    {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
    }
    m_log = core::OpenFile(file, "w");
    if (!m_log)
    {
        core::Log::Error("digest", "cannot write the digest log \"{}\"", file.string());
        return false;
    }
    std::fputs("vblank\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\tdisplay\n", m_log.get());
    m_vram_buf.resize(psx::kCanonicalVramBytes);
    return true;
}

void DigestLogger::RecordVBlank(std::uint64_t frame, std::span<const std::int16_t> audio_pcm)
{
    if (!m_log)
    {
        return;
    }
    const psx::MemoryArenas* arenas = psx::ActiveArenas();
    const std::span<const std::uint8_t> ram(arenas->Resolve(psx::kArenaRangeBase),
                                            psx::kArenaTotalBytes);
    std::array<std::uint8_t, psx::kArenaScratchpadBytes> sp_buf{};
    const std::span<const std::uint8_t> scratchpad = arenas->CanonicalizeScratchpad(sp_buf)
                                                         ? std::span<const std::uint8_t>(sp_buf)
                                                         : std::span<const std::uint8_t>{};
    const bool vram_ok = psx::ReadCanonicalVram16(m_vram_buf);
    const std::span<const std::uint8_t> vram =
        vram_ok ? std::span<const std::uint8_t>(m_vram_buf) : std::span<const std::uint8_t>{};
    const std::span<const std::uint8_t> spu_ram(psx::GlobalSpu().Ram(), psx::kSpuRamSize);

    const VBlankDigests digests =
        ComputeVBlankDigests(frame, ram, scratchpad, vram, spu_ram, audio_pcm);

    std::fprintf(m_log.get(),
                 "%" PRIu64 "\t%016" PRIx64 "\t%016" PRIx64 "\t%016" PRIx64 "\t%016" PRIx64
                 "\t%016" PRIx64 "\t%d\n",
                 digests.frame, digests.ram, digests.scratchpad, digests.vram, digests.spu_ram,
                 digests.audio_pcm, psx::GetVideoStats().display_on ? 1 : 0);
}

void DigestLogger::Close()
{
    m_vram_buf.clear();
    if (m_log)
    {
        std::fflush(m_log.get());
        m_log.reset();
    }
}

} // namespace engine
