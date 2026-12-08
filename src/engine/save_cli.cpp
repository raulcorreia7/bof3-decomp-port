#include "engine/save_cli.h"

#include "psx/memcard.h"

#include "core/endian.h"
#include "core/fs.h"
#include "core/strings.h"
#include "engine/options.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine
{
namespace
{
constexpr std::uint8_t kSlotInUse = 0x51U;
constexpr std::uint8_t kSlotFree = 0xA0U;
constexpr std::uint16_t kNextBlockNone = 0xFFFFU;
constexpr std::size_t kDirNameOffset = 0x0AU;
constexpr std::size_t kDirNameLen = 20U;
constexpr std::size_t kDirSizeOffset = 0x04U;
constexpr std::size_t kDirNextOffset = 0x08U;
constexpr std::size_t kDirChecksumOffset = 0x7FU;
constexpr std::size_t kAreaOffset = 0x224U;
constexpr std::size_t kZennyOffset = 0x878U;
constexpr std::size_t kLevelOffset = 0xEA8U;
constexpr std::size_t kTimeHourOffset = 0xEACU;
constexpr std::size_t kTimeMinOffset = 0xEADU;
constexpr std::size_t kTimeSecOffset = 0xEAEU;
constexpr std::size_t kExpOffset = 0xEB0U;
constexpr std::uint32_t kU16Mask = 0xFFFFU;
constexpr std::uint32_t kByteMask = 0xFFU;
constexpr unsigned kNibbleShift = 4U;
constexpr std::uint8_t kNibbleMask = 0x0FU;
constexpr int kHexAlphaBase = 10;
constexpr std::string_view kDefaultSlotFilename = "BASLUS-00422BOF30000";

struct SaveSlotFields
{
    int slot = 1;
    std::string filename;
    std::uint16_t checksum = 0;
    bool checksum_valid = false;
    std::optional<std::uint32_t> area;
    std::optional<std::uint32_t> zenny;
    std::optional<std::uint32_t> level;
    std::optional<std::uint32_t> exp;
    std::optional<std::uint32_t> play_time_hours;
    std::optional<std::uint32_t> play_time_minutes;
    std::optional<std::uint32_t> play_time_seconds;
    std::string raw_hex;
};

std::string HexEncode(std::span<const std::uint8_t> bytes)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(bytes.size() * 2U);
    for (std::size_t i = 0; i < bytes.size(); ++i)
    {
        out[i * 2U] = kHex[(bytes[i] >> kNibbleShift) & kNibbleMask];
        out[(i * 2U) + 1U] = kHex[bytes[i] & kNibbleMask];
    }
    return out;
}

int HexNibble(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return kHexAlphaBase + (c - 'a');
    }
    if (c >= 'A' && c <= 'F')
    {
        return kHexAlphaBase + (c - 'A');
    }
    return -1;
}

bool HexDecode(std::string_view hex, std::span<std::uint8_t> out)
{
    if (hex.size() != out.size() * 2U)
    {
        return false;
    }
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        const int hi = HexNibble(hex[i * 2U]);
        const int lo = HexNibble(hex[(i * 2U) + 1U]);
        if (hi < 0 || lo < 0)
        {
            return false;
        }
        out[i] = static_cast<std::uint8_t>((hi << kNibbleShift) | lo);
    }
    return true;
}

bool IsValidMemCard(std::span<const std::uint8_t> data)
{
    return data.size() == psx::kMemCardSize && data[0] == 'M' && data[1] == 'C';
}

std::string ReadDirFilename(std::span<const std::uint8_t> card, int slot)
{
    const std::size_t off =
        (static_cast<std::size_t>(slot) * psx::kMemCardFrameSize) + kDirNameOffset;
    std::string name;
    for (std::size_t i = 0; i < kDirNameLen; ++i)
    {
        const char ch = static_cast<char>(card[off + i]);
        if (ch == '\0')
        {
            break;
        }
        name.push_back(ch);
    }
    return name;
}

int ResolveExportSlot(std::span<const std::uint8_t> card, int requested_slot)
{
    if (requested_slot >= 1 && std::cmp_less_equal(requested_slot, psx::kMemCardSlotCount))
    {
        const std::size_t off = static_cast<std::size_t>(requested_slot) * psx::kMemCardFrameSize;
        return card[off] == kSlotInUse ? requested_slot : 0;
    }
    int first_occupied = 0;
    for (int s = 1; std::cmp_less_equal(s, psx::kMemCardSlotCount); ++s)
    {
        const std::size_t off = static_cast<std::size_t>(s) * psx::kMemCardFrameSize;
        if (card[off] != kSlotInUse)
        {
            continue;
        }
        if (first_occupied == 0)
        {
            first_occupied = s;
        }
        if (ReadDirFilename(card, s).find("BOF3") != std::string::npos)
        {
            return s;
        }
    }
    return first_occupied;
}

SaveSlotFields ExtractFields(std::span<const std::uint8_t> card, int slot)
{
    const std::size_t block_off = static_cast<std::size_t>(slot) * psx::kMemCardBlockSize;
    const auto block = card.subspan(block_off, psx::kMemCardBlockSize);
    SaveSlotFields f{};
    f.slot = slot;
    f.filename = ReadDirFilename(card, slot);
    f.checksum = core::ReadLe16(block.data() + kBof3ChecksumOffset);
    f.checksum_valid = VerifyBof3SaveChecksum(block);
    f.area = block[kAreaOffset];
    f.zenny = core::ReadLe32(block.data() + kZennyOffset);
    f.level = block[kLevelOffset];
    f.exp = core::ReadLe32(block.data() + kExpOffset);
    f.play_time_hours = block[kTimeHourOffset];
    f.play_time_minutes = block[kTimeMinOffset];
    f.play_time_seconds = block[kTimeSecOffset];
    f.raw_hex = HexEncode(block);
    return f;
}

std::string SerializeToml(const SaveSlotFields& f)
{
    toml::table tbl;
    tbl.insert("slot", static_cast<std::int64_t>(f.slot));
    tbl.insert("filename", f.filename);
    tbl.insert("checksum", static_cast<std::int64_t>(f.checksum));
    tbl.insert("checksum_valid", f.checksum_valid);
    tbl.insert("area", static_cast<std::int64_t>(f.area.value_or(0U)));
    tbl.insert("zenny", static_cast<std::int64_t>(f.zenny.value_or(0U)));
    tbl.insert("level", static_cast<std::int64_t>(f.level.value_or(0U)));
    tbl.insert("exp", static_cast<std::int64_t>(f.exp.value_or(0U)));
    tbl.insert("play_time_hours", static_cast<std::int64_t>(f.play_time_hours.value_or(0U)));
    tbl.insert("play_time_minutes", static_cast<std::int64_t>(f.play_time_minutes.value_or(0U)));
    tbl.insert("play_time_seconds", static_cast<std::int64_t>(f.play_time_seconds.value_or(0U)));
    tbl.insert("raw_hex", f.raw_hex);
    std::ostringstream oss;
    oss << tbl << '\n';
    return oss.str();
}

std::string SerializeJson(const SaveSlotFields& f)
{
    return std::format("{{\n"
                       "  \"slot\": {},\n"
                       "  \"filename\": \"{}\",\n"
                       "  \"checksum\": {},\n"
                       "  \"checksum_valid\": {},\n"
                       "  \"area\": {},\n"
                       "  \"zenny\": {},\n"
                       "  \"level\": {},\n"
                       "  \"exp\": {},\n"
                       "  \"play_time_hours\": {},\n"
                       "  \"play_time_minutes\": {},\n"
                       "  \"play_time_seconds\": {},\n"
                       "  \"raw_hex\": \"{}\"\n"
                       "}}\n",
                       f.slot, f.filename, f.checksum, f.checksum_valid ? "true" : "false",
                       f.area.value_or(0U), f.zenny.value_or(0U), f.level.value_or(0U),
                       f.exp.value_or(0U), f.play_time_hours.value_or(0U),
                       f.play_time_minutes.value_or(0U), f.play_time_seconds.value_or(0U),
                       f.raw_hex);
}

std::optional<std::uint32_t> ReadTomlU32(toml::node_view<const toml::node> node)
{
    if (const auto v = node.value<std::int64_t>(); v && *v >= 0)
    {
        return static_cast<std::uint32_t>(*v);
    }
    return std::nullopt;
}

bool ParseTomlFields(std::string_view text, SaveSlotFields& out, std::string& error_out)
{
    toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        error_out = std::string(parsed.error().description());
        return false;
    }
    const toml::table& tbl = parsed.table();
    out.slot = static_cast<int>(tbl["slot"].value_or<std::int64_t>(0));
    out.filename = tbl["filename"].value_or(std::string{});
    out.area = ReadTomlU32(tbl["area"]);
    out.zenny = ReadTomlU32(tbl["zenny"]);
    out.level = ReadTomlU32(tbl["level"]);
    out.exp = ReadTomlU32(tbl["exp"]);
    out.play_time_hours = ReadTomlU32(tbl["play_time_hours"]);
    out.play_time_minutes = ReadTomlU32(tbl["play_time_minutes"]);
    out.play_time_seconds = ReadTomlU32(tbl["play_time_seconds"]);
    out.raw_hex = tbl["raw_hex"].value_or(std::string{});
    return true;
}

std::optional<std::string_view> FindJsonValue(std::string_view text, std::string_view key)
{
    const std::string needle = "\"" + std::string(key) + "\"";
    const std::size_t pos = text.find(needle);
    if (pos == std::string_view::npos)
    {
        return std::nullopt;
    }
    const std::size_t colon = text.find(':', pos + needle.size());
    if (colon == std::string_view::npos)
    {
        return std::nullopt;
    }
    std::string_view rest = core::TrimAscii(text.substr(colon + 1U));
    if (rest.empty())
    {
        return std::nullopt;
    }
    if (rest.front() == '"')
    {
        rest.remove_prefix(1U);
        const std::size_t end_q = rest.find('"');
        return end_q != std::string_view::npos ? std::optional(rest.substr(0, end_q))
                                               : std::nullopt;
    }
    const std::size_t end_tok = rest.find_first_of(",}\r\n \t");
    return rest.substr(0, end_tok);
}

std::optional<std::uint32_t> ReadJsonU32(std::string_view text, std::string_view key)
{
    const auto val = FindJsonValue(text, key);
    if (!val)
    {
        return std::nullopt;
    }
    std::uint32_t parsed = 0U;
    const auto [ptr, ec] = std::from_chars(val->data(), val->data() + val->size(), parsed);
    return (ec == std::errc{} && ptr == val->data() + val->size()) ? std::optional(parsed)
                                                                   : std::nullopt;
}

bool ParseJsonFields(std::string_view text, SaveSlotFields& out, std::string& error_out)
{
    if (text.find('{') == std::string_view::npos)
    {
        error_out = "invalid JSON save file";
        return false;
    }
    if (const auto slot = ReadJsonU32(text, "slot"))
    {
        out.slot = static_cast<int>(*slot);
    }
    if (const auto name = FindJsonValue(text, "filename"))
    {
        out.filename = std::string(*name);
    }
    out.area = ReadJsonU32(text, "area");
    out.zenny = ReadJsonU32(text, "zenny");
    out.level = ReadJsonU32(text, "level");
    out.exp = ReadJsonU32(text, "exp");
    out.play_time_hours = ReadJsonU32(text, "play_time_hours");
    out.play_time_minutes = ReadJsonU32(text, "play_time_minutes");
    out.play_time_seconds = ReadJsonU32(text, "play_time_seconds");
    if (const auto hex = FindJsonValue(text, "raw_hex"))
    {
        out.raw_hex = std::string(*hex);
    }
    return true;
}

void FormatBlankMemCard(std::vector<std::uint8_t>& card)
{
    card.assign(psx::kMemCardSize, 0U);
    card[0] = 'M';
    card[1] = 'C';
    card[kDirChecksumOffset] = psx::MemCardFrameChecksum(
        std::span<const std::uint8_t, psx::kMemCardFrameSize>(card.data(), psx::kMemCardFrameSize));
    for (std::size_t s = 1U; s <= psx::kMemCardSlotCount; ++s)
    {
        std::uint8_t* frame = card.data() + (s * psx::kMemCardFrameSize);
        frame[0] = kSlotFree;
        core::WriteLe16(frame + kDirNextOffset, kNextBlockNone);
        frame[kDirChecksumOffset] = psx::MemCardFrameChecksum(
            std::span<const std::uint8_t, psx::kMemCardFrameSize>(frame, psx::kMemCardFrameSize));
    }
}

void WriteDirEntry(std::span<std::uint8_t> card, int slot, std::string_view filename)
{
    std::uint8_t* frame = card.data() + (static_cast<std::size_t>(slot) * psx::kMemCardFrameSize);
    std::memset(frame, 0, psx::kMemCardFrameSize);
    frame[0] = kSlotInUse;
    core::WriteLe32(frame + kDirSizeOffset, static_cast<std::uint32_t>(psx::kMemCardBlockSize));
    core::WriteLe16(frame + kDirNextOffset, kNextBlockNone);
    const std::string_view effective = filename.empty() ? kDefaultSlotFilename : filename;
    const std::size_t len = std::min(effective.size(), kDirNameLen);
    std::memcpy(frame + kDirNameOffset, effective.data(), len);
    frame[kDirChecksumOffset] = psx::MemCardFrameChecksum(
        std::span<const std::uint8_t, psx::kMemCardFrameSize>(frame, psx::kMemCardFrameSize));
}

void ApplyFieldOverrides(const SaveSlotFields& f, std::span<std::uint8_t> block)
{
    if (f.area)
    {
        block[kAreaOffset] = static_cast<std::uint8_t>(*f.area & kByteMask);
    }
    if (f.zenny)
    {
        core::WriteLe32(block.data() + kZennyOffset, *f.zenny);
    }
    if (f.level)
    {
        block[kLevelOffset] = static_cast<std::uint8_t>(*f.level & kByteMask);
    }
    if (f.exp)
    {
        core::WriteLe32(block.data() + kExpOffset, *f.exp);
    }
    if (f.play_time_hours)
    {
        block[kTimeHourOffset] = static_cast<std::uint8_t>(*f.play_time_hours & kByteMask);
    }
    if (f.play_time_minutes)
    {
        block[kTimeMinOffset] = static_cast<std::uint8_t>(*f.play_time_minutes & kByteMask);
    }
    if (f.play_time_seconds)
    {
        block[kTimeSecOffset] = static_cast<std::uint8_t>(*f.play_time_seconds & kByteMask);
    }
}

SaveFormat ResolveFormat(const Options& options)
{
    const std::string explicit_fmt = core::LowerAscii(options.save_format);
    if (explicit_fmt == "json")
    {
        return SaveFormat::Json;
    }
    if (explicit_fmt == "toml")
    {
        return SaveFormat::Toml;
    }
    const std::string ext = core::LowerAscii(options.save_io.extension().string());
    return ext == ".json" ? SaveFormat::Json : SaveFormat::Toml;
}

bool LoadOrFormatCard(const std::filesystem::path& mcr_path, std::vector<std::uint8_t>& card,
                      std::string& error_out)
{
    std::error_code ec;
    if (!std::filesystem::exists(mcr_path, ec))
    {
        FormatBlankMemCard(card);
        return true;
    }
    auto existing = core::ReadFileBytes(mcr_path, &error_out);
    if (!existing || !IsValidMemCard(*existing))
    {
        error_out = "existing target is not a valid 128 KB PS1 memory card";
        return false;
    }
    card = std::move(*existing);
    return true;
}

int ResolveTargetSlot(int requested_slot, int file_slot)
{
    if (requested_slot >= 1)
    {
        return requested_slot;
    }
    return file_slot >= 1 ? file_slot : 1;
}

} // namespace

std::uint16_t ComputeBof3SaveChecksum(std::span<const std::uint8_t> block)
{
    if (block.size() < kBof3PayloadOffset + kBof3PayloadLength)
    {
        return 0U;
    }
    std::uint32_t sum = 0U;
    for (std::uint32_t i = 0; i < kBof3PayloadLength; ++i)
    {
        const std::uint32_t off = kBof3PayloadOffset + i;
        if (off == kBof3ChecksumOffset || off == kBof3ChecksumOffset + 1U)
        {
            continue;
        }
        sum += block[off];
    }
    return static_cast<std::uint16_t>(sum & kU16Mask);
}

bool VerifyBof3SaveChecksum(std::span<const std::uint8_t> block)
{
    if (block.size() < kBof3PayloadOffset + kBof3PayloadLength)
    {
        return false;
    }
    const std::uint16_t stored = core::ReadLe16(block.data() + kBof3ChecksumOffset);
    return stored == ComputeBof3SaveChecksum(block);
}

void UpdateBof3SaveChecksum(std::span<std::uint8_t> block)
{
    if (block.size() < kBof3PayloadOffset + kBof3PayloadLength)
    {
        return;
    }
    core::WriteLe16(block.data() + kBof3ChecksumOffset, ComputeBof3SaveChecksum(block));
}

bool ExportMcrSlot(const std::filesystem::path& mcr_path, const std::filesystem::path& out_path,
                   int slot, SaveFormat format, std::string& error_out)
{
    const auto card = core::ReadFileBytes(mcr_path, &error_out);
    if (!card || !IsValidMemCard(*card))
    {
        if (error_out.empty())
        {
            error_out = "not a valid 128 KB PS1 memory card image";
        }
        return false;
    }
    const int target_slot = ResolveExportSlot(*card, slot);
    if (target_slot == 0)
    {
        error_out = "no matching occupied save slot found in memory card";
        return false;
    }
    const SaveSlotFields fields = ExtractFields(*card, target_slot);
    const std::string text =
        (format == SaveFormat::Json) ? SerializeJson(fields) : SerializeToml(fields);
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    return core::WriteFileAtomic(out_path, bytes, &error_out);
}

bool ImportMcrSlot(const std::filesystem::path& mcr_path, const std::filesystem::path& in_path,
                   int slot, SaveFormat format, std::string& error_out)
{
    const auto in_bytes = core::ReadFileBytes(in_path, &error_out);
    if (!in_bytes)
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(in_bytes->data()), in_bytes->size());
    SaveSlotFields fields{};
    const bool parsed = (format == SaveFormat::Json) ? ParseJsonFields(text, fields, error_out)
                                                     : ParseTomlFields(text, fields, error_out);
    if (!parsed)
    {
        return false;
    }
    const int target_slot = ResolveTargetSlot(slot, fields.slot);
    if (target_slot < 1 || std::cmp_greater(target_slot, psx::kMemCardSlotCount))
    {
        error_out = "save slot must be between 1 and 15";
        return false;
    }
    std::vector<std::uint8_t> card;
    if (!LoadOrFormatCard(mcr_path, card, error_out))
    {
        return false;
    }
    const std::size_t block_off = static_cast<std::size_t>(target_slot) * psx::kMemCardBlockSize;
    const auto block = std::span(card).subspan(block_off, psx::kMemCardBlockSize);
    if (!fields.raw_hex.empty() && !HexDecode(fields.raw_hex, block))
    {
        error_out = "raw_hex must be exactly 16384 hex characters (8192 bytes)";
        return false;
    }
    ApplyFieldOverrides(fields, block);
    UpdateBof3SaveChecksum(block);
    WriteDirEntry(card, target_slot, fields.filename);
    return core::WriteFileAtomic(mcr_path, card, &error_out);
}

int RunSaveCli(const Options& options)
{
    const std::string cmd = core::LowerAscii(options.save_cmd);
    if ((cmd != "export" && cmd != "import") || options.save_mcr.empty() || options.save_io.empty())
    {
        std::fprintf(stderr, "Usage: bof3 save export|import <mcr_path> <file_path> [--slot N] "
                             "[--format toml|json]\n");
        return 2;
    }
    const SaveFormat format = ResolveFormat(options);
    std::string error;
    const bool ok =
        (cmd == "export")
            ? ExportMcrSlot(options.save_mcr, options.save_io, options.save_slot, format, error)
            : ImportMcrSlot(options.save_mcr, options.save_io, options.save_slot, format, error);
    if (!ok)
    {
        std::fprintf(stderr, "bof3 save %s failed: %s\n", cmd.c_str(), error.c_str());
        return 1;
    }
    std::printf("bof3 save %s succeeded: %s\n", cmd.c_str(),
                (cmd == "export" ? options.save_io : options.save_mcr).string().c_str());
    return 0;
}

} // namespace engine
