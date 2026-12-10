#include "game/save_codec.h"

#include "core/endian.h"
#include "core/strings.h"
#include "machine/save_codec.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace bof3
{
namespace
{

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
constexpr int kHexAlphaBase = 10;
constexpr std::string_view kDefaultSlotFilename = "BASLUS-00422BOF300";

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

SaveSlotFields ExtractFields(std::span<const std::uint8_t> block, int slot,
                             std::string_view filename)
{
    SaveSlotFields f{};
    f.slot = slot;
    f.filename = std::string(filename);
    f.checksum = core::ReadLe16(block.data() + kBof3ChecksumOffset);
    f.checksum_valid = VerifyBof3SaveChecksum(block);
    f.area = block[kAreaOffset];
    f.zenny = core::ReadLe32(block.data() + kZennyOffset);
    f.level = block[kLevelOffset];
    f.exp = core::ReadLe32(block.data() + kExpOffset);
    f.play_time_hours = block[kTimeHourOffset];
    f.play_time_minutes = block[kTimeMinOffset];
    f.play_time_seconds = block[kTimeSecOffset];
    f.raw_hex = core::HexEncode(block);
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

std::string EscapeJsonString(std::string_view input)
{
    constexpr unsigned char kControlLimit = 0x20U;
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
    {
        const auto uc = static_cast<unsigned char>(ch);
        switch (uc)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (uc < kControlLimit)
            {
                out += std::format("\\u{:04x}", static_cast<unsigned>(uc));
            }
            else
            {
                out.push_back(static_cast<char>(uc));
            }
            break;
        }
    }
    return out;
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
                       f.slot, EscapeJsonString(f.filename), f.checksum,
                       f.checksum_valid ? "true" : "false", f.area.value_or(0U),
                       f.zenny.value_or(0U), f.level.value_or(0U), f.exp.value_or(0U),
                       f.play_time_hours.value_or(0U), f.play_time_minutes.value_or(0U),
                       f.play_time_seconds.value_or(0U), EscapeJsonString(f.raw_hex));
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

bool DecodeJsonUnicodeEscape(std::string_view text, std::size_t& pos, std::string& out)
{
    constexpr std::size_t kUnicodeDigits = 4U;
    if (pos + kUnicodeDigits > text.size())
    {
        return false;
    }
    std::uint32_t cp = 0U;
    for (std::size_t i = 0; i < kUnicodeDigits; ++i)
    {
        const int nib = HexNibble(text[pos++]);
        if (nib < 0)
        {
            return false;
        }
        cp = (cp << kNibbleShift) | static_cast<std::uint32_t>(nib);
    }
    out.push_back(static_cast<char>(cp & kByteMask));
    return true;
}

bool DecodeJsonEscape(std::string_view text, std::size_t& pos, std::string& out)
{
    if (pos >= text.size())
    {
        return false;
    }
    const char esc = text[pos++];
    switch (esc)
    {
    case '"':
    case '\\':
    case '/':
        out.push_back(esc);
        return true;
    case 'b':
        out.push_back('\b');
        return true;
    case 'f':
        out.push_back('\f');
        return true;
    case 'n':
        out.push_back('\n');
        return true;
    case 'r':
        out.push_back('\r');
        return true;
    case 't':
        out.push_back('\t');
        return true;
    case 'u':
        return DecodeJsonUnicodeEscape(text, pos, out);
    default:
        return false;
    }
}

std::optional<std::string> ParseJsonString(std::string_view text, std::size_t& pos)
{
    if (pos >= text.size() || text[pos] != '"')
    {
        return std::nullopt;
    }
    ++pos;
    std::string out;
    while (pos < text.size())
    {
        const char ch = text[pos++];
        if (ch == '"')
        {
            return out;
        }
        if (ch == '\\')
        {
            if (!DecodeJsonEscape(text, pos, out))
            {
                return std::nullopt;
            }
            continue;
        }
        out.push_back(ch);
    }
    return std::nullopt;
}

void SkipJsonWhitespace(std::string_view text, std::size_t& pos) noexcept
{
    while (pos < text.size() &&
           (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n'))
    {
        ++pos;
    }
}

void SkipJsonBracketed(std::string_view text, std::size_t& pos)
{
    int depth = 0;
    while (pos < text.size())
    {
        if (text[pos] == '"')
        {
            (void)ParseJsonString(text, pos);
            continue;
        }
        if (text[pos] == '{' || text[pos] == '[')
        {
            ++depth;
        }
        else if ((text[pos] == '}' || text[pos] == ']') && --depth == 0)
        {
            ++pos;
            return;
        }
        ++pos;
    }
}

void SkipJsonValue(std::string_view text, std::size_t& pos)
{
    SkipJsonWhitespace(text, pos);
    if (pos >= text.size())
    {
        return;
    }
    if (text[pos] == '"')
    {
        (void)ParseJsonString(text, pos);
        return;
    }
    if (text[pos] == '{' || text[pos] == '[')
    {
        SkipJsonBracketed(text, pos);
        return;
    }
    while (pos < text.size() && text[pos] != ',' && text[pos] != '}' && text[pos] != ']')
    {
        ++pos;
    }
}

std::optional<std::string> ParseJsonNextKey(std::string_view text, std::size_t& pos)
{
    SkipJsonWhitespace(text, pos);
    if (pos < text.size() && text[pos] == ',')
    {
        ++pos;
        SkipJsonWhitespace(text, pos);
    }
    if (pos >= text.size() || text[pos] == '}')
    {
        return std::nullopt;
    }
    auto parsed_key = ParseJsonString(text, pos);
    if (!parsed_key)
    {
        return std::nullopt;
    }
    SkipJsonWhitespace(text, pos);
    if (pos >= text.size() || text[pos] != ':')
    {
        return std::nullopt;
    }
    ++pos;
    SkipJsonWhitespace(text, pos);
    if (pos >= text.size())
    {
        return std::nullopt;
    }
    return parsed_key;
}

std::optional<std::string> FindJsonValue(std::string_view text, std::string_view key)
{
    std::size_t pos = text.find('{');
    if (pos == std::string_view::npos)
    {
        return std::nullopt;
    }
    ++pos;
    while (pos < text.size())
    {
        const auto parsed_key = ParseJsonNextKey(text, pos);
        if (!parsed_key)
        {
            return std::nullopt;
        }
        if (*parsed_key == key)
        {
            if (text[pos] == '"')
            {
                return ParseJsonString(text, pos);
            }
            const std::size_t end_tok = text.find_first_of(",}\r\n \t", pos);
            return std::string(text.substr(
                pos, end_tok == std::string_view::npos ? text.size() - pos : end_tok - pos));
        }
        SkipJsonValue(text, pos);
    }
    return std::nullopt;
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

class CBof3SaveSlotCodec final : public machine::ISaveSlotCodec
{
public:
    [[nodiscard]] std::string_view DefaultSlotFilename() const noexcept override
    {
        return kDefaultSlotFilename;
    }

    [[nodiscard]] bool MatchesFilename(std::string_view filename) const noexcept override
    {
        return filename.find("BOF3") != std::string_view::npos;
    }

    [[nodiscard]] std::string ExportBlock(std::span<const std::uint8_t> block, int slot,
                                          std::string_view filename,
                                          machine::SaveFormat format) const override
    {
        const SaveSlotFields fields = ExtractFields(block, slot, filename);
        return format == machine::SaveFormat::Json ? SerializeJson(fields) : SerializeToml(fields);
    }

    [[nodiscard]] bool ImportBlock(std::string_view text, machine::SaveFormat format,
                                   std::span<std::uint8_t> block, int& io_slot,
                                   std::string& io_filename, std::string& error_out) const override
    {
        SaveSlotFields fields{};
        const bool parsed = (format == machine::SaveFormat::Json)
                                ? ParseJsonFields(text, fields, error_out)
                                : ParseTomlFields(text, fields, error_out);
        if (!parsed)
        {
            return false;
        }
        if (io_slot <= 0)
        {
            io_slot = fields.slot > 0 ? fields.slot : 1;
        }
        io_filename = fields.filename;
        if (!fields.raw_hex.empty() && !HexDecode(fields.raw_hex, block))
        {
            error_out = "raw_hex must be exactly 16384 hex characters (8192 bytes)";
            return false;
        }
        ApplyFieldOverrides(fields, block);
        UpdateBof3SaveChecksum(block);
        return true;
    }
};

}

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

const machine::ISaveSlotCodec& Bof3SaveSlotCodec() noexcept
{
    static const CBof3SaveSlotCodec s_codec{};
    return s_codec;
}

}
