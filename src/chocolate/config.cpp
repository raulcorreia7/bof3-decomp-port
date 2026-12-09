#include "chocolate/config.h"

#include "psx/cd.h"

#include "core/fs.h"
#include "core/strings.h"
#include "frontend/host.h"
#include "frontend/video_sdl3.h"

#include <cstddef>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace chocolate
{
namespace
{

#ifndef BOF3_VERSION
#define BOF3_VERSION "0.1"
#endif

std::string_view Unquote(std::string_view val) noexcept
{
    const bool quoted = val.size() >= 2U && (val.front() == '"' || val.front() == '\'') &&
                        val.back() == val.front();
    return quoted ? val.substr(1U, val.size() - 2U) : val;
}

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

void ApplyConfigEntry(std::string_view key, std::string_view val, Config& out)
{
    if (key == "disc")
    {
        out.disc = Unquote(val);
    }
    else if (key == "card1")
    {
        out.card1 = Unquote(val);
    }
    else if (key == "card2")
    {
        out.card2 = Unquote(val);
    }
    else if (key == "fullscreen")
    {
        ApplyBool(val, out.fullscreen);
    }
}

} // namespace

Options ParseOptions(int argc, char** argv)
{
    Options opt;
    const std::span<char*> args(argv, argc > 0 ? static_cast<std::size_t>(argc) : 0U);
    for (std::size_t i = 1U; i < args.size(); ++i)
    {
        const std::string_view arg(args[i]);
        if (arg == "-h" || arg == "--help")
        {
            opt.help = true;
        }
        else if (arg == "--version")
        {
            opt.version = true;
        }
        else if (arg == "--fullscreen")
        {
            opt.fullscreen = true;
        }
        else if (!arg.starts_with('-') && opt.disc.empty())
        {
            opt.disc = arg;
        }
        else
        {
            opt.invalid = true;
        }
    }
    return opt;
}

std::string HelpText(std::string_view exe_name)
{
    return std::format("Usage: {} [DISC] [--fullscreen] [--version] [--help]\n\n"
                       "Faithful PlayStation 1 port of Breath of Fire III.\n\n"
                       "Arguments:\n"
                       "  DISC           Path to .cue image or extracted disc folder\n"
                       "  --fullscreen   Start in fullscreen (toggle: F11 / Alt+Enter)\n"
                       "  --version      Print version and exit\n"
                       "  -h, --help     Show this help\n",
                       exe_name);
}

std::string VersionText()
{
    return std::format("bof3-chocolate {}\n", BOF3_VERSION);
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
        if (eq != std::string_view::npos)
        {
            ApplyConfigEntry(core::LowerAscii(core::TrimAscii(line.substr(0, eq))),
                             core::TrimAscii(line.substr(eq + 1U)), out);
        }
    }
}

Config LoadConfig(const std::filesystem::path& exe_dir, const std::filesystem::path& cfg_dir)
{
    Config cfg;
    std::error_code ec;
    std::filesystem::path path;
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

void ApplyFaithfulDefaults(bool fullscreen, std::string_view title)
{
    const std::string title_str(title);
    frontend::SetHeadlessMode(false);
    frontend::SetWindowTitle(title_str.c_str());
    frontend::SetInternalResolution(1U);
    frontend::SetAspectMode(static_cast<int>(frontend::AspectMode::ConsolePar));
    frontend::SetPresentLinearFilter(false);
    frontend::SetOutputFilter(static_cast<int>(frontend::OutputFilter::Nearest));
    frontend::SetPostFilter(static_cast<int>(frontend::PostFilter::None));
    frontend::SetDitherMode(0);
    frontend::SetColor24Bit(false);
    frontend::SetChromaSmoothing(false);
    frontend::SetAntiAliasMode(0);
    frontend::SetTextureFilter(static_cast<int>(frontend::TextureFilter::Nearest));
    frontend::SetTextureScaleAlgo(0);
    frontend::SetTextureScale(0);
    frontend::SetFlashReduction(false);
    frontend::SetVsyncMode(frontend::kVsyncOff);
    psx::SetFastCdLoad(false);
    if (fullscreen)
    {
        frontend::SetFullscreen(true);
    }
}

} // namespace chocolate
