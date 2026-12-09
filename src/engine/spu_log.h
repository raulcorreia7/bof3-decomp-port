#pragma once

#include "core/raii.h"

#include <cstdint>
#include <filesystem>

namespace engine
{

class SpuLogger
{
public:
    SpuLogger() = default;
    ~SpuLogger();

    SpuLogger(const SpuLogger&) = delete;
    SpuLogger& operator=(const SpuLogger&) = delete;

    bool Open(const std::filesystem::path& file);

    void Advance() noexcept { ++m_vblank; }

    void Close();

private:
    static void OnSpuWrite(std::uint32_t reg_offset, std::uint16_t value, void* user);

    core::UniqueFile m_log;
    std::uint64_t m_vblank = 0;
};

}
