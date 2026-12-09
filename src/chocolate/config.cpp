#include "chocolate/config.h"

#include "core/fs.h"
#include "core/strings.h"
#include "platform/platform.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace chocolate
{
namespace
{

constexpr int kDecimalBase = 10;
constexpr float kMinVolume = 0.0F;
constexpr float kMaxVolume = 1.0F;

bool ParseInt64(std::string_view text, std::int64_t& out) noexcept
{
    if (text.empty())
    {
        return false;
    }
    const char* const begin = text.data();
    const char* const end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, out, kDecimalBase);
    return ec == std::errc{} && ptr == end;
}

std::string_view StripComment(std::string_view line) noexcept
{
    bool in_quotes = false;
    for (std::size_t i = 0; i < line.size(); ++i)
    {
        if (line[i] == '"' && (i == 0U || line[i - 1U] != '\\'))
        {
            in_quotes = !in_quotes;
        }
        else if (line[i] == '#' && !in_quotes)
        {
            return line.substr(0, i);
        }
    }
    return line;
}

std::string UnquoteValue(std::string_view raw)
{
    const std::string_view trimmed = core::TrimAscii(raw);
    if (trimmed.size() < 2U)
    {
        return std::string(trimmed);
    }
    const char quote = trimmed.front();
    if ((quote != '"' && quote != '\'') || trimmed.back() != quote)
    {
        return std::string(trimmed);
    }
    const std::string_view inner = trimmed.substr(1U, trimmed.size() - 2U);
    if (quote == '\'')
    {
        return std::string(inner);
    }
    std::string out;
    out.reserve(inner.size());
    for (std::size_t i = 0; i < inner.size(); ++i)
    {
        if (inner[i] == '\\' && i + 1U < inner.size())
        {
            out.push_back(inner[++i]);
        }
        else
        {
            out.push_back(inner[i]);
        }
    }
    return out;
}

std::optional<bool> ParseBool(std::string_view raw)
{
    const std::string lower = core::LowerAscii(core::TrimAscii(raw));
    if (lower == "1" || lower == "true" || lower == "yes" || lower == "on")
    {
        return true;
    }
    if (lower == "0" || lower == "false" || lower == "no" || lower == "off")
    {
        return false;
    }
    return std::nullopt;
}

std::optional<float> ParseFloat(std::string_view raw)
{
    const std::string owned(core::TrimAscii(raw));
    if (owned.empty())
    {
        return std::nullopt;
    }
    char* end = nullptr;
    const float value = std::strtof(owned.c_str(), &end);
    if (end != owned.c_str() + owned.size())
    {
        return std::nullopt;
    }
    return value;
}

std::size_t EventPrefixLength(std::string_view text) noexcept
{
    if (!text.starts_with("display:") && !text.starts_with("image:"))
    {
        return 0U;
    }
    const std::size_t plus = text.find('+');
    return plus == std::string_view::npos ? text.size() : plus;
}

void ApplyBoolKey(std::string_view val, bool& field)
{
    if (const auto parsed = ParseBool(val))
    {
        field = *parsed;
    }
}

void ApplyConfigKey(std::string_view key, std::string_view val, Config& out)
{
    const std::string k = core::LowerAscii(core::TrimAscii(key));
    if (k == "disc")
    {
        out.disc = UnquoteValue(val);
    }
    else if (k == "fullscreen")
    {
        ApplyBoolKey(val, out.fullscreen);
    }
    else if (k == "integer_scale")
    {
        ApplyBoolKey(val, out.integer_scale);
    }
    else if (k == "volume")
    {
        if (const auto v = ParseFloat(val))
        {
            out.volume = std::clamp(*v, kMinVolume, kMaxVolume);
        }
    }
    else if (k == "muted")
    {
        ApplyBoolKey(val, out.muted);
    }
    else if (k == "save_dir")
    {
        out.save_dir = UnquoteValue(val);
    }
}

struct OptionSpec
{
    std::string_view name;
    int arity = 0;
    void (*apply)(Options& opt, std::span<const char* const> args) = nullptr;
};

template <bool Options::* Field>
void SetFlag(Options& opt, [[maybe_unused]] std::span<const char* const> args)
{
    opt.*Field = true;
}

template <std::filesystem::path Options::* Field>
void SetPath(Options& opt, std::span<const char* const> args)
{
    opt.*Field = args[0];
}

constexpr std::array<OptionSpec, 16> kOptionSpecs = {{
    {"--help", 0, SetFlag<&Options::help>},
    {"-h", 0, SetFlag<&Options::help>},
    {"--headless", 0, SetFlag<&Options::headless>},
    {"--mute-audio", 0, SetFlag<&Options::mute_audio>},
    {"--vanilla", 0, [](Options&, std::span<const char* const>) {}},
    {"--fullscreen", 0,
     [](Options& o, std::span<const char* const>)
     {
         o.fullscreen = true;
         o.fullscreen_given = true;
     }},
    {"--integer-scale", 0,
     [](Options& o, std::span<const char* const>)
     {
         o.integer_scale = true;
         o.integer_scale_given = true;
     }},
    {"--disc", 1, SetPath<&Options::disc>},
    {"--config", 1, SetPath<&Options::config>},
    {"--input", 1, SetPath<&Options::input_script>},
    {"--out", 1, SetPath<&Options::out_dir>},
    {"--digest-log", 1, SetPath<&Options::digest_log>},
    {"--frames", 1,
     [](Options& o, std::span<const char* const> a) { (void)ParseInt64(a[0], o.frames); }},
    {"--shot", 1,
     [](Options& o, std::span<const char* const> a) { o.shots = ParseAnchorList(a[0]); }},
    {"--dump-vram", 2,
     [](Options& o, std::span<const char* const> a)
     {
         o.dump_at = ParseAnchorList(a[0]);
         o.dump_path = a[1];
     }},
    {"--no-audio-output", 0, SetFlag<&Options::mute_audio>},
}};

const OptionSpec* FindOption(std::string_view arg) noexcept
{
    for (const OptionSpec& spec : kOptionSpecs)
    {
        if (spec.name == arg)
        {
            return &spec;
        }
    }
    return nullptr;
}

std::size_t ApplyMatchedOption(const OptionSpec& spec, std::span<char*> args, std::size_t index,
                               Options& opt)
{
    const auto arity = static_cast<std::size_t>(spec.arity);
    if (index + arity >= args.size())
    {
        return 0U;
    }
    std::array<const char*, 2> values{};
    for (std::size_t k = 0; k < arity; ++k)
    {
        values[k] = args[index + 1U + k];
    }
    spec.apply(opt, std::span<const char* const>(values.data(), arity));
    return arity;
}

std::string_view NextLine(std::string_view text, std::size_t& pos) noexcept
{
    const std::size_t nl = text.find('\n', pos);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos);
    pos = nl == std::string_view::npos ? text.size() : nl + 1U;
    return line;
}

std::optional<std::filesystem::path> ExtractDiscPathLine(std::string_view line)
{
    const std::size_t eq = line.find('=');
    if (eq == std::string_view::npos ||
        core::LowerAscii(core::TrimAscii(line.substr(0, eq))) != "path")
    {
        return std::nullopt;
    }
    const std::string val = UnquoteValue(line.substr(eq + 1U));
    return val.empty() ? std::nullopt : std::optional<std::filesystem::path>(val);
}

void AppendTomlDiscCandidate(const std::filesystem::path& toml_path,
                             std::vector<std::filesystem::path>& out)
{
    std::error_code ec;
    if (toml_path.empty() || !std::filesystem::is_regular_file(toml_path, ec))
    {
        return;
    }
    const auto bytes = core::ReadFileBytes(toml_path);
    if (!bytes)
    {
        return;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    if (const auto disc = ReadDiscPathFromToml(text); disc && !disc->empty())
    {
        out.push_back(*disc);
    }
}

} // namespace

bool ParseVBlankAnchor(std::string_view text, VBlankAnchor& out)
{
    const std::string_view trimmed = core::TrimAscii(text);
    const std::size_t ev_len = EventPrefixLength(trimmed);
    out = VBlankAnchor{.event = std::string(trimmed.substr(0, ev_len)), .offset = 0};
    if (ev_len == trimmed.size())
    {
        return ev_len > 0U;
    }
    const std::size_t off_start = ev_len == 0U ? 0U : ev_len + 1U;
    return ParseInt64(trimmed.substr(off_start), out.offset);
}

std::vector<VBlankAnchor> ParseAnchorList(std::string_view list)
{
    std::vector<VBlankAnchor> anchors;
    while (!list.empty())
    {
        const std::size_t comma = list.find(',');
        VBlankAnchor anchor;
        if (!ParseVBlankAnchor(list.substr(0, comma), anchor))
        {
            break;
        }
        anchors.push_back(std::move(anchor));
        list.remove_prefix(comma == std::string_view::npos ? list.size() : comma + 1U);
    }
    return anchors;
}

Options ParseOptions(int argc, char** argv)
{
    Options opt;
    const std::span<char*> args(argv, argc > 0 ? static_cast<std::size_t>(argc) : 0U);
    for (std::size_t i = 1U; i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (const OptionSpec* spec = FindOption(arg))
        {
            i += ApplyMatchedOption(*spec, args, i, opt);
        }
        else if (!arg.starts_with('-') && opt.disc.empty())
        {
            opt.disc = arg;
        }
    }
    return opt;
}

std::string HelpText(std::string_view exe_name)
{
    return std::format("Usage: {} [DISC] [options]\n"
                       "\n"
                       "Faithful, minimal PlayStation 1 port of Breath of Fire III.\n"
                       "\n"
                       "Options:\n"
                       "  --disc <path>        Path to .cue image or extracted disc folder\n"
                       "  --config <path>      Path to chocolate.cfg plain-text config\n"
                       "  --fullscreen         Start in fullscreen (toggle: F11 / Alt+Enter)\n"
                       "  --integer-scale      Use integer scaling instead of 4:3 (toggle: F10)\n"
                       "  --mute-audio         Disable audio device output\n"
                       "  --headless           Run without a window (for verification)\n"
                       "  --frames <N>         Stop after N VBlanks\n"
                       "  --input <path>       Play a VBlank input script\n"
                       "  --shot <anchors>     Capture PNG screenshot(s) into --out\n"
                       "  --dump-vram <A> <P>  Dump 1024x512 VRAM PPM at anchor(s) A to path P\n"
                       "  --out <dir>          Output folder for screenshots\n"
                       "  --digest-log <path>  Write per-VBlank determinism digests (TSV)\n"
                       "  -h, --help           Show this help\n",
                       exe_name);
}

void ParsePlainConfig(std::string_view text, Config& out)
{
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::string_view line = core::TrimAscii(StripComment(NextLine(text, pos)));
        const std::size_t eq = line.find('=');
        if (eq != std::string_view::npos)
        {
            ApplyConfigKey(line.substr(0, eq), line.substr(eq + 1U), out);
        }
    }
}

std::optional<std::filesystem::path> ReadDiscPathFromToml(std::string_view text)
{
    bool in_disc_section = false;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::string_view line = core::TrimAscii(StripComment(NextLine(text, pos)));
        if (line.empty())
        {
            continue;
        }
        if (line.front() == '[' && line.back() == ']')
        {
            in_disc_section =
                core::LowerAscii(core::TrimAscii(line.substr(1U, line.size() - 2U))) == "disc";
        }
        else if (in_disc_section)
        {
            if (auto found = ExtractDiscPathLine(line))
            {
                return found;
            }
        }
    }
    return std::nullopt;
}

std::vector<std::filesystem::path> DiscCandidates(const Options& opt, const Config& cfg,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& config_dir,
                                                  const std::filesystem::path& cwd)
{
    std::vector<std::filesystem::path> candidates;
    if (!opt.disc.empty())
    {
        candidates.push_back(opt.disc);
    }
    if (const char* env_disc = core::GetEnv("BOF3_DISC");
        env_disc != nullptr && env_disc[0] != '\0')
    {
        candidates.emplace_back(env_disc);
    }
    if (!cfg.disc.empty())
    {
        candidates.push_back(cfg.disc);
    }
    if (!exe_dir.empty())
    {
        AppendTomlDiscCandidate(exe_dir / "bof3.toml", candidates);
    }
    if (!config_dir.empty() && config_dir != exe_dir)
    {
        AppendTomlDiscCandidate(config_dir / "bof3.toml", candidates);
    }
    if (!exe_dir.empty())
    {
        candidates.push_back(exe_dir);
    }
    if (!cwd.empty())
    {
        candidates.push_back(cwd);
    }
    return candidates;
}

} // namespace chocolate
