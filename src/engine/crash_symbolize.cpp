#include "core/fs.h"
#include "engine/crash.h"
#include "platform/platform.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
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

constexpr std::size_t kHexPtrWidth = sizeof(std::uintptr_t) * 2U;
constexpr std::size_t kHexBase = 16U;
constexpr std::string_view kSymbolsMarker = "\nSymbols:\n";

struct ParsedBacktrace
{
    std::string build_id;
    std::uintptr_t module_base = 0U;
    std::string executable;
    std::vector<std::uintptr_t> stack;
    bool has_symbols = false;
    std::size_t symbols_pos = std::string::npos;
};

std::string_view TrimLineEnd(std::string_view line) noexcept
{
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
    {
        line.remove_suffix(1U);
    }
    return line;
}

bool ParseHexUintPtr(std::string_view text, std::uintptr_t& out) noexcept
{
    text = TrimLineEnd(text);
    if (text.starts_with("0x") || text.starts_with("0X"))
    {
        text.remove_prefix(2U);
    }
    if (text.empty())
    {
        return false;
    }
    const auto [end, ec] =
        std::from_chars(text.data(), text.data() + text.size(), out, static_cast<int>(kHexBase));
    return ec == std::errc{} && end == text.data() + text.size();
}

void ParseBacktraceHeaderLine(std::string_view line, ParsedBacktrace& out)
{
    if (line.starts_with("build_id: "))
    {
        out.build_id = std::string(line.substr(std::string_view("build_id: ").size()));
    }
    else if (line.starts_with("module_base: "))
    {
        std::uintptr_t base = 0U;
        if (ParseHexUintPtr(line.substr(std::string_view("module_base: ").size()), base))
        {
            out.module_base = base;
        }
    }
    else if (line.starts_with("executable: "))
    {
        out.executable = std::string(line.substr(std::string_view("executable: ").size()));
    }
}

void ParseStackAddressLines(std::string_view text, std::vector<std::uintptr_t>& out)
{
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        const std::string_view line = TrimLineEnd(text.substr(pos, end - pos));
        pos = (nl == std::string_view::npos) ? text.size() : (nl + 1U);
        if (line.empty())
        {
            break;
        }
        std::uintptr_t addr = 0U;
        if (ParseHexUintPtr(line, addr))
        {
            out.push_back(addr);
        }
    }
}

ParsedBacktrace ParseBacktraceText(std::string_view text)
{
    ParsedBacktrace out{};
    const std::size_t sym_pos = text.find(kSymbolsMarker);
    if (sym_pos != std::string_view::npos)
    {
        out.has_symbols = true;
        out.symbols_pos = sym_pos + 1U;
        text = text.substr(0U, sym_pos);
    }
    const std::size_t stack_pos = text.find("\nStack:\n");
    const std::string_view header =
        (stack_pos == std::string_view::npos) ? text : text.substr(0U, stack_pos);
    std::size_t pos = 0U;
    while (pos < header.size())
    {
        const std::size_t nl = header.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? header.size() : nl;
        const std::string_view line = TrimLineEnd(header.substr(pos, end - pos));
        pos = (nl == std::string_view::npos) ? header.size() : (nl + 1U);
        ParseBacktraceHeaderLine(line, out);
    }
    if (stack_pos != std::string_view::npos)
    {
        ParseStackAddressLines(text.substr(stack_pos + std::string_view("\nStack:\n").size()),
                               out.stack);
    }
    return out;
}

std::string FormatSymbolizedSection(std::span<const core::SymbolizedFrame> frames)
{
    std::string out = "Symbols:\n";
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        const core::SymbolizedFrame& f = frames[i];
        if (f.resolved)
        {
            out += std::format("#{:02} {} + 0x{:x} [0x{:0{}x}]\n", i, f.symbol, f.offset, f.address,
                               kHexPtrWidth);
        }
        else
        {
            out += std::format("#{:02} [0x{:0{}x}]\n", i, f.address, kHexPtrWidth);
        }
    }
    return out;
}

std::filesystem::path ResolveBundleBacktracePath(const std::filesystem::path& path)
{
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec))
    {
        return path / "backtrace.txt";
    }
    return path;
}

std::filesystem::path ResolveSymbolBinaryPath(const std::filesystem::path& binary_override,
                                              std::string_view recorded_exe)
{
    if (!binary_override.empty())
    {
        return binary_override;
    }
    std::error_code ec;
    if (!recorded_exe.empty() && std::filesystem::exists(std::filesystem::path(recorded_exe), ec))
    {
        return {recorded_exe};
    }
    const core::ProcessBinaryInfo self = core::ReadProcessBinaryInfo();
    return {self.executable_path};
}

void SetStatusOut(std::string* status_out, std::string_view msg)
{
    if (status_out != nullptr)
    {
        *status_out = msg;
    }
}

bool WriteSymbolizedBacktrace(const std::filesystem::path& bt_path, std::string text,
                              const ParsedBacktrace& parsed, const core::SymbolizeResult& res,
                              std::string* status_out)
{
    if (parsed.has_symbols)
    {
        text.resize(parsed.symbols_pos);
    }
    else if (!text.ends_with("\n\n"))
    {
        text += text.ends_with('\n') ? "\n" : "\n\n";
    }
    text += FormatSymbolizedSection(res.frames);
    const std::span<const std::uint8_t> out_bytes(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    if (!core::WriteFileAtomic(bt_path, out_bytes, status_out))
    {
        return false;
    }
    SetStatusOut(status_out, "ok");
    return true;
}

bool CanAutoSymbolizePending(const std::filesystem::path& bt_path,
                             std::string_view expected_build_id)
{
    const std::optional<std::vector<std::uint8_t>> bytes = core::ReadFileBytes(bt_path);
    if (!bytes)
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    bool build_id_matches = false;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        const std::string_view sv = TrimLineEnd(text.substr(pos, end - pos));
        pos = end + 1U;
        if (sv == "Symbols:")
        {
            return false;
        }
        if (sv.starts_with("build_id: "))
        {
            build_id_matches =
                (sv.substr(std::string_view("build_id: ").size()) == expected_build_id);
        }
    }
    return build_id_matches;
}

}

bool SymbolizeCrashBundle(const std::filesystem::path& bundle_or_backtrace,
                          const std::filesystem::path& binary_override, std::string* status_out)
{
    const std::filesystem::path bt_path = ResolveBundleBacktracePath(bundle_or_backtrace);
    const std::optional<std::vector<std::uint8_t>> bytes = core::ReadFileBytes(bt_path, status_out);
    if (!bytes)
    {
        return false;
    }
    std::string text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    const ParsedBacktrace parsed = ParseBacktraceText(text);
    if (parsed.has_symbols && binary_override.empty())
    {
        SetStatusOut(status_out, "already symbolized");
        return true;
    }
    if (parsed.stack.empty())
    {
        SetStatusOut(status_out, "no stack addresses in backtrace.txt");
        return false;
    }
    const std::filesystem::path binary =
        ResolveSymbolBinaryPath(binary_override, parsed.executable);
    const core::SymbolizeResult res =
        core::SymbolizeAddressesPlatform(binary, parsed.build_id, parsed.module_base, parsed.stack);
    if (!res.supported || !res.ok)
    {
        SetStatusOut(status_out, res.status);
        return false;
    }
    return WriteSymbolizedBacktrace(bt_path, std::move(text), parsed, res, status_out);
}

std::size_t SymbolizePendingCrashBundles(const std::filesystem::path& crash_root,
                                         std::string_view expected_build_id,
                                         const std::filesystem::path& binary_path)
{
    if (crash_root.empty() || expected_build_id.empty())
    {
        return 0U;
    }
    std::error_code ec;
    std::size_t decoded = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(crash_root, ec))
    {
        if (!entry.is_directory(ec))
        {
            continue;
        }
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("crash-"))
        {
            continue;
        }
        const std::filesystem::path bt_path = entry.path() / "backtrace.txt";
        if (!CanAutoSymbolizePending(bt_path, expected_build_id))
        {
            continue;
        }
        if (SymbolizeCrashBundle(entry.path(), binary_path, nullptr))
        {
            ++decoded;
        }
    }
    return decoded;
}

}
