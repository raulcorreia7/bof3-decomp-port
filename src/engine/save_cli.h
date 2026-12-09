#pragma once

#include "engine/options.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace engine
{

enum class SaveFormat : std::uint8_t
{
    Toml = 0,
    Json = 1,
};

class ISaveSlotCodec
{
public:
    virtual ~ISaveSlotCodec() = default;

    [[nodiscard]] virtual std::string_view DefaultSlotFilename() const noexcept = 0;
    [[nodiscard]] virtual bool MatchesFilename(std::string_view filename) const noexcept = 0;
    [[nodiscard]] virtual std::string ExportBlock(std::span<const std::uint8_t> block, int slot,
                                                  std::string_view filename,
                                                  SaveFormat format) const = 0;
    [[nodiscard]] virtual bool ImportBlock(std::string_view text, SaveFormat format,
                                           std::span<std::uint8_t> block, int& io_slot,
                                           std::string& io_filename,
                                           std::string& error_out) const = 0;
};

void SetSaveSlotCodec(const ISaveSlotCodec* codec) noexcept;

[[nodiscard]] bool ExportMcrSlot(const std::filesystem::path& mcr_path,
                                 const std::filesystem::path& out_path, int slot, SaveFormat format,
                                 std::string& error_out);

[[nodiscard]] bool ImportMcrSlot(const std::filesystem::path& mcr_path,
                                 const std::filesystem::path& in_path, int slot, SaveFormat format,
                                 std::string& error_out);

[[nodiscard]] int RunSaveCli(const Options& options);

}
