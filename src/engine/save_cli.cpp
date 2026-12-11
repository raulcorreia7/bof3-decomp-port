#include "engine/save_cli.h"

#include "psx/memcard.h"

#include "core/fs.h"
#include "core/strings.h"
#include "engine/options.h"
#include "machine/save_codec.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{

int ResolveExportSlot(std::span<const std::uint8_t> card, int requested_slot,
                      const machine::ISaveSlotCodec& codec)
{
    if (requested_slot >= 1 && std::cmp_less_equal(requested_slot, psx::kMemCardSlotCount))
    {
        return psx::IsMemCardSlotOccupied(card, requested_slot) ? requested_slot : 0;
    }
    int first_occupied = 0;
    for (int s = 1; std::cmp_less_equal(s, psx::kMemCardSlotCount); ++s)
    {
        if (!psx::IsMemCardSlotOccupied(card, s))
        {
            continue;
        }
        if (first_occupied == 0)
        {
            first_occupied = s;
        }
        if (codec.MatchesFilename(psx::ReadMemCardSlotFilename(card, s)))
        {
            return s;
        }
    }
    return first_occupied;
}

machine::SaveFormat ResolveFormat(const Options& options)
{
    const std::string explicit_fmt = core::LowerAscii(options.save_format);
    if (explicit_fmt == "json")
    {
        return machine::SaveFormat::Json;
    }
    if (explicit_fmt == "toml")
    {
        return machine::SaveFormat::Toml;
    }
    const std::string ext = core::LowerAscii(options.save_io.extension().string());
    return ext == ".json" ? machine::SaveFormat::Json : machine::SaveFormat::Toml;
}

bool LoadOrFormatCard(const std::filesystem::path& mcr_path, std::vector<std::uint8_t>& card,
                      std::string& error_out)
{
    std::error_code ec;
    if (!std::filesystem::exists(mcr_path, ec))
    {
        psx::FormatBlankMemCard(card);
        return true;
    }
    const auto existing = core::ReadFileBytes(mcr_path, &error_out);
    if (!existing || !psx::IsMemCardImage(*existing))
    {
        if (error_out.empty())
        {
            error_out = "existing memory card image is not a valid 128 KB PS1 card";
        }
        return false;
    }
    card = *existing;
    return true;
}

}

bool ExportMcrSlot(const machine::ISaveSlotCodec& codec, const std::filesystem::path& mcr_path,
                   const std::filesystem::path& out_path, int slot, machine::SaveFormat format,
                   std::string& error_out)
{
    const auto card = core::ReadFileBytes(mcr_path, &error_out);
    if (!card || !psx::IsMemCardImage(*card))
    {
        if (error_out.empty())
        {
            error_out = "not a valid 128 KB PS1 memory card image";
        }
        return false;
    }
    const int target_slot = ResolveExportSlot(*card, slot, codec);
    if (target_slot == 0)
    {
        error_out = "no matching occupied save slot found in memory card";
        return false;
    }
    const std::size_t block_off = static_cast<std::size_t>(target_slot) * psx::kMemCardBlockSize;
    const auto block = std::span(*card).subspan(block_off, psx::kMemCardBlockSize);
    const std::string filename = psx::ReadMemCardSlotFilename(*card, target_slot);
    const std::string text = codec.ExportBlock(block, target_slot, filename, format);
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    return core::WriteFileAtomic(out_path, bytes, &error_out);
}

bool ImportMcrSlot(const machine::ISaveSlotCodec& codec, const std::filesystem::path& mcr_path,
                   const std::filesystem::path& in_path, int slot, machine::SaveFormat format,
                   std::string& error_out)
{
    const auto in_bytes = core::ReadFileBytes(in_path, &error_out);
    if (!in_bytes)
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(in_bytes->data()), in_bytes->size());
    std::vector<std::uint8_t> card;
    if (!LoadOrFormatCard(mcr_path, card, error_out))
    {
        return false;
    }
    std::vector<std::uint8_t> block(psx::kMemCardBlockSize, 0U);
    int target_slot = slot;
    std::string filename;
    if (!codec.ImportBlock(text, format, block, target_slot, filename, error_out))
    {
        return false;
    }
    if (target_slot < 1 || std::cmp_greater(target_slot, psx::kMemCardSlotCount))
    {
        error_out = "save slot must be between 1 and 15";
        return false;
    }
    if (!psx::CanWriteSingleBlockSlot(card, target_slot))
    {
        error_out = "target slot belongs to a multi-block save or reserved region";
        return false;
    }
    const std::size_t block_off = static_cast<std::size_t>(target_slot) * psx::kMemCardBlockSize;
    std::ranges::copy(block, card.begin() + static_cast<std::ptrdiff_t>(block_off));
    const std::string_view effective =
        filename.empty() ? codec.DefaultSlotFilename() : std::string_view(filename);
    psx::WriteMemCardSlotEntry(card, target_slot, effective);
    return core::WriteFileAtomic(mcr_path, card, &error_out);
}

int RunSaveCli(const Options& options, const machine::ISaveSlotCodec* codec)
{
    const std::string cmd = core::LowerAscii(options.save_cmd);
    if ((cmd != "export" && cmd != "import") || options.save_mcr.empty() || options.save_io.empty())
    {
        std::fprintf(stderr, "Usage: bof3 --save-export|--save-import <mcr_path> <file_path> "
                             "[--slot N] [--format toml|json]\n");
        return 2;
    }
    if (codec == nullptr)
    {
        std::fprintf(stderr, "save %s failed: no save slot codec registered\n", cmd.c_str());
        return 1;
    }
    const machine::SaveFormat format = ResolveFormat(options);
    std::string error;
    const bool ok = (cmd == "export") ? ExportMcrSlot(*codec, options.save_mcr, options.save_io,
                                                      options.save_slot, format, error)
                                      : ImportMcrSlot(*codec, options.save_mcr, options.save_io,
                                                      options.save_slot, format, error);
    if (!ok)
    {
        std::fprintf(stderr, "save %s failed: %s\n", cmd.c_str(), error.c_str());
        return 1;
    }
    std::printf("save %s succeeded: %s\n", cmd.c_str(),
                (cmd == "export" ? options.save_io : options.save_mcr).string().c_str());
    return 0;
}

}
