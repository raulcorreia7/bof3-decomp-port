#include "spu_log.h"

#include "core/log.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>

namespace {
std::FILE* g_log = nullptr;
std::uint64_t g_frame = 0;
}

// NOLINTBEGIN(bugprone-reserved-identifier)
extern "C" {
void __real_Psyz_SpuWrite(unsigned int reg_offset, unsigned short value);

void __wrap_Psyz_SpuWrite(unsigned int reg_offset, unsigned short value) {
    constexpr unsigned kFifo = 0x1A8;
    if (g_log != nullptr && reg_offset != kFifo) {
        std::fprintf(g_log, "%llu %03x %04x\n", static_cast<unsigned long long>(g_frame),
                     reg_offset, static_cast<unsigned>(value));
    }
    __real_Psyz_SpuWrite(reg_offset, value);
}
}

// NOLINTEND(bugprone-reserved-identifier)

namespace bof3 {

bool OpenSpuLog(const std::filesystem::path& file) {
    g_log = std::fopen(file.string().c_str(), "w");
    if (g_log == nullptr) {
        Log::Error("audio", "cannot write the SPU log \"{}\"", file.string());
    }
    return g_log != nullptr;
}

void AdvanceSpuLog() {
    ++g_frame;
}

void CloseSpuLog() {
    if (g_log != nullptr) {
        std::fclose(g_log);
        g_log = nullptr;
    }
}

}
