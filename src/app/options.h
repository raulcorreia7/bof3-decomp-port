#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bof3
{
struct Options
{
    std::filesystem::path disc;
    std::filesystem::path config;
    std::filesystem::path log_file;
    std::string log_level;
    int verbosity = 0;
    bool help = false;
    bool help_all = false;
    bool load_only = false;
    bool list_missing = false;
    long dump_after = 0;
    std::string dump_path;
    unsigned internal_res = 0;
    bool internal_res_given = false;
    std::uint32_t soak_seed = 0;
    std::filesystem::path input_script;

    bool headless = false;
    long frames = 0;
    std::string until_image;
    std::vector<long> shots;
    bool vram_dump = false;
    std::filesystem::path out_dir;
    std::filesystem::path report;
    std::filesystem::path audio_out;
    std::filesystem::path spu_log;
    std::string diff_function;
    unsigned diff_nth = 1;
};

std::string HelpText(bool all);

Options ParseOptions(int argc, char** argv);

struct Settings
{
    std::filesystem::path disc;
    unsigned internal_res = 0;
    unsigned window_width = 0;
    unsigned window_height = 0;
    std::string log_level = {};
};

Settings ReadSettings(const std::filesystem::path& file);

bool SaveDiscSetting(const std::filesystem::path& file, const std::filesystem::path& disc);

bool SaveWindowSize(const std::filesystem::path& file, unsigned width, unsigned height);

unsigned EffectiveInternalRes(const Options& options, const Settings& settings);

std::vector<std::filesystem::path> DiscCandidates(const Options& options, const Settings& settings,
                                                  const std::filesystem::path& exe_dir,
                                                  const std::filesystem::path& current_dir);

}
