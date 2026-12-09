#include "spu_log.h"

#include "psx/audio.h"

#include "core/fs.h"
#include "core/log.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>

namespace engine
{
namespace
{
constexpr unsigned kSpuFifoReg = 0x1A8U;
}

SpuLogger::~SpuLogger()
{
    Close();
}

void SpuLogger::OnSpuWrite(std::uint32_t reg_offset, std::uint16_t value, void* user)
{
    auto* self = static_cast<SpuLogger*>(user);
    if (self != nullptr && self->m_log && reg_offset != kSpuFifoReg)
    {
        std::fprintf(self->m_log.get(), "%llu %03x %04x\n",
                     static_cast<unsigned long long>(self->m_vblank), reg_offset,
                     static_cast<unsigned>(value));
    }
}

bool SpuLogger::Open(const std::filesystem::path& file)
{
    Close();
    m_log = core::OpenFile(file, "w");
    if (!m_log)
    {
        core::Log::Error("audio", "cannot write the SPU log \"{}\"", file.string());
        return false;
    }
    m_vblank = 0;
    psx::SetSpuWriteObserver(&SpuLogger::OnSpuWrite, this);
    return true;
}

void SpuLogger::Close()
{
    if (m_log)
    {
        psx::SetSpuWriteObserver(nullptr, nullptr);
        m_log.reset();
    }
}

}
