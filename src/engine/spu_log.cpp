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

SpuLogger* s_active_logger = nullptr;
}

SpuLogger::~SpuLogger()
{
    Close();
}

void SpuLogger::OnSpuWrite(std::uint32_t reg_offset, std::uint16_t value)
{
    SpuLogger* self = s_active_logger;
    if (self != nullptr && self->m_log && reg_offset != kSpuFifoReg)
    {
        std::fprintf(self->m_log.get(), "%llu %03x %04x\n",
                     static_cast<unsigned long long>(self->m_frame), reg_offset,
                     static_cast<unsigned>(value));
    }
}

bool SpuLogger::Open(const std::filesystem::path& file)
{
    Close();
    m_log.reset(core::OpenFile(file, "w"));
    if (!m_log)
    {
        core::Log::Error("audio", "cannot write the SPU log \"{}\"", file.string());
        return false;
    }
    m_frame = 0;
    s_active_logger = this;
    psx::SetSpuWriteObserver(&SpuLogger::OnSpuWrite);
    return true;
}

void SpuLogger::Close()
{
    if (s_active_logger == this)
    {
        psx::SetSpuWriteObserver(nullptr);
        s_active_logger = nullptr;
    }
    m_log.reset();
}

}
