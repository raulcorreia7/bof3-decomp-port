#include "spu_log.h"

#include "psx/backend.h"

#include "core/log.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>

namespace engine
{
namespace
{
constexpr unsigned kSpuFifoReg = 0x1A8U;

SpuLogger* s_active_logger = nullptr;
} // namespace

SpuLogger::~SpuLogger()
{
    Close();
}

void SpuLogger::OnSpuWrite(std::uint32_t reg_offset, std::uint16_t value)
{
    SpuLogger* self = s_active_logger;
    if (self != nullptr && self->m_log != nullptr && reg_offset != kSpuFifoReg)
    {
        std::fprintf(self->m_log, "%llu %03x %04x\n",
                     static_cast<unsigned long long>(self->m_frame), reg_offset,
                     static_cast<unsigned>(value));
    }
}

bool SpuLogger::Open(const std::filesystem::path& file)
{
    Close();
    m_log = std::fopen(file.string().c_str(), "w");
    if (m_log == nullptr)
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
    if (m_log != nullptr)
    {
        std::fclose(m_log);
        m_log = nullptr;
    }
}

} // namespace engine
