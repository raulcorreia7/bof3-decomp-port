#pragma once

#include <cstdint>
#include <cstdio>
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

    void Advance() noexcept { ++m_frame; }

    void Close();

private:
    static void OnSpuWrite(std::uint32_t reg_offset, std::uint16_t value);

    std::FILE* m_log = nullptr;
    std::uint64_t m_frame = 0;
};

} // namespace engine
