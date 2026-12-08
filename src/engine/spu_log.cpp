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

std::FILE* s_log = nullptr;
std::uint64_t s_frame = 0;

void OnSpuWrite(std::uint32_t reg_offset, std::uint16_t value)
{
    if (s_log != nullptr && reg_offset != kSpuFifoReg)
    {
        std::fprintf(s_log, "%llu %03x %04x\n", static_cast<unsigned long long>(s_frame),
                     reg_offset, static_cast<unsigned>(value));
    }
}

}

bool OpenSpuLog(const std::filesystem::path& file)
{
    s_log = std::fopen(file.string().c_str(), "w");
    if (s_log == nullptr)
    {
        core::Log::Error("audio", "cannot write the SPU log \"{}\"", file.string());
        return false;
    }
    psx::SetSpuWriteObserver(OnSpuWrite);
    return true;
}

void AdvanceSpuLog()
{
    ++s_frame;
}

void CloseSpuLog()
{
    psx::SetSpuWriteObserver(nullptr);
    if (s_log != nullptr)
    {
        std::fclose(s_log);
        s_log = nullptr;
    }
}

}
