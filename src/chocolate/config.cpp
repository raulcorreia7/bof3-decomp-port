#include "chocolate/config.h"

#include "core/clock.h"
#include "core/fs.h"
#include "core/strings.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace chocolate
{
namespace
{

constexpr int kDecimalBase = 10;

void ApplyBool(std::string_view raw, bool& out)
{
    const std::string v = core::LowerAscii(raw);
    if (v == "1" || v == "true" || v == "yes" || v == "on")
    {
        out = true;
    }
    else if (v == "0" || v == "false" || v == "no" || v == "off")
    {
        out = false;
    }
}

void ApplyArg(std::string_view arg, std::span<char*> args, std::size_t& i, Options& opt)
{
    const auto has = [&](std::size_t n) { return i + n < args.size(); };
    const std::array<std::pair<std::string_view, bool*>, 4> bools = {{
        {"-h", &opt.help},
        {"--help", &opt.help},
        {"--headless", &opt.headless},
        {"--mute-audio", &opt.mute_audio},
    }};
    for (const auto& [flag, dst] : bools)
    {
        if (arg == flag)
        {
            *dst = true;
            return;
        }
    }
    const std::array<std::pair<std::string_view, std::filesystem::path*>, 4> paths = {{
        {"--disc", &opt.disc},
        {"--config", &opt.config},
        {"--out", &opt.out_dir},
        {"--digest-log", &opt.digest_log},
    }};
    for (const auto& [flag, dst] : paths)
    {
        if (arg == flag && has(1U))
        {
            *dst = args[++i];
            return;
        }
    }
    if (arg == "--fullscreen")
    {
        opt.fullscreen = true;
    }
    else if (arg == "--integer-scale")
    {
        opt.integer_scale = true;
    }
    else if (arg == "--frames" && has(1U))
    {
        const std::string_view s(args[++i]);
        (void)std::from_chars(s.data(), s.data() + s.size(), opt.frames, kDecimalBase);
    }
    else if (arg == "--shot" && has(1U))
    {
        opt.shots = core::ParseAnchorList(args[++i]);
    }
    else if (arg == "--dump-vram" && has(2U))
    {
        opt.dump_at = core::ParseAnchorList(args[++i]);
        opt.dump_path = args[++i];
    }
    else if (arg != "--vanilla" && !arg.starts_with('-') && opt.disc.empty())
    {
        opt.disc = arg;
    }
}

} // namespace

Options ParseOptions(int argc, char** argv)
{
    Options opt;
    const std::span<char*> args(argv, argc > 0 ? static_cast<std::size_t>(argc) : 0U);
    for (std::size_t i = 1U; i < args.size(); ++i)
    {
        ApplyArg(args[i], args, i, opt);
    }
    return opt;
}

std::string HelpText(std::string_view exe_name)
{
    return std::format("Usage: {} [DISC] [options]\n\n"
                       "Faithful, minimal PlayStation 1 port of Breath of Fire III.\n\n"
                       "Options:\n"
                       "  --disc <path>        Path to .cue image or extracted disc folder\n"
                       "  --config <path>      Path to chocolate.cfg plain-text config\n"
                       "  --fullscreen         Start in fullscreen (toggle: F11 / Alt+Enter)\n"
                       "  --integer-scale      Integer scaling instead of 4:3 (toggle: F10)\n"
                       "  --mute-audio         Disable audio device output\n"
                       "  --headless           Run without a window (for verification)\n"
                       "  --frames <N>         Stop after N VBlanks\n"
                       "  --shot <anchors>     Capture PNG screenshot(s) into --out\n"
                       "  --dump-vram <A> <P>  Dump 1024x512 VRAM PPM at anchor(s) A to path P\n"
                       "  --out <dir>          Output folder for screenshots\n"
                       "  --digest-log <path>  Write per-VBlank determinism digests (TSV)\n"
                       "  -h, --help           Show this help\n",
                       exe_name);
}

void ParsePlainConfig(std::string_view text, Config& out)
{
    for (std::size_t pos = 0U; pos < text.size();)
    {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? nl : nl - pos);
        pos = nl == std::string_view::npos ? text.size() : nl + 1U;
        line = line.substr(0, line.find('#'));
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos)
        {
            continue;
        }
        const std::string key = core::LowerAscii(core::TrimAscii(line.substr(0, eq)));
        const std::string_view val = core::TrimAscii(line.substr(eq + 1U));
        if (key == "disc")
        {
            const bool quoted = val.size() >= 2U && (val.front() == '"' || val.front() == '\'') &&
                                val.back() == val.front();
            out.disc = quoted ? val.substr(1U, val.size() - 2U) : val;
        }
        else if (key == "fullscreen")
        {
            ApplyBool(val, out.fullscreen);
        }
        else if (key == "integer_scale")
        {
            ApplyBool(val, out.integer_scale);
        }
    }
}

Config LoadConfig(const Options& opt, const std::filesystem::path& exe_dir,
                  const std::filesystem::path& cfg_dir)
{
    Config cfg;
    std::error_code ec;
    std::filesystem::path path = opt.config;
    for (const auto& dir : {exe_dir, cfg_dir})
    {
        if (path.empty() && !dir.empty() &&
            std::filesystem::is_regular_file(dir / "chocolate.cfg", ec))
        {
            path = dir / "chocolate.cfg";
        }
    }
    if (const auto bytes = path.empty() ? std::nullopt : core::ReadFileBytes(path))
    {
        ParsePlainConfig({reinterpret_cast<const char*>(bytes->data()), bytes->size()}, cfg);
    }
    return cfg;
}

} // namespace chocolate
