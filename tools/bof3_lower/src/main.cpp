#include "config.h"
#include "lowerer.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

void PrintUsage(std::ostream& os) {
    os << "Usage: bof3_lower [options] <input.c> [-- <clang-args>...]\n"
       << "\n"
       << "Options:\n"
       << "  -o <file>              Write lowered 64-bit C99 to <file> (default: stdout)\n"
       << "  --config <toml>        Load declarative overrides from bof3_lower.toml\n"
       << "  --require-all-rules    Fail if any rule in --config matches 0 AST nodes\n"
       << "  --overlay <id>         Prefix overlay-owned symbols with ov_<id>__\n"
       << "  --overlay-dir <dir>    Treat declarations in headers under <dir> as overlay-owned\n"
       << "  --emit-globals <path>  Strip non-const RAM globals/statics into psx_globals.h\n"
       << "  --symbols <path>       Load PS1 symbol addresses (name = 0x80xxxxxx)\n"
       << "  --resource-dir <dir>   Override Clang builtin resource directory\n"
       << "  --verbose              Print pass statistics to stderr\n"
       << "  -h, --help             Show this help message\n";
}

bool WriteTextFile(const std::string& path, const std::string& content, std::string& error) {
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        error = "failed to open output file: " + path;
        return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    if (!out) {
        error = "failed to write output file: " + path;
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    bof3::LowerOptions opts;
#ifdef BOF3_CLANG_RESOURCE_DIR
    opts.resource_dir = BOF3_CLANG_RESOURCE_DIR;
#endif
    std::vector<std::string> extra_clang_args;

    bool after_dashdash = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (after_dashdash) {
            extra_clang_args.push_back(arg);
            continue;
        }
        if (arg == "--") {
            after_dashdash = true;
            continue;
        }
        if (arg == "-h" || arg == "--help") {
            PrintUsage(std::cout);
            return 0;
        }
        auto need_val = [&](const std::string& flag) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "bof3_lower: missing value for " << flag << "\n";
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "-o") {
            opts.output_path = need_val(arg);
        } else if (arg == "--config") {
            opts.config_path = need_val(arg);
        } else if (arg == "--require-all-rules") {
            opts.require_all_rules = true;
        } else if (arg == "--overlay") {
            opts.overlay_id = need_val(arg);
        } else if (arg == "--overlay-dir") {
            opts.overlay_dir = need_val(arg);
        } else if (arg == "--emit-globals") {
            opts.emit_globals_path = need_val(arg);
        } else if (arg == "--symbols") {
            opts.symbols_path = need_val(arg);
        } else if (arg == "--resource-dir") {
            opts.resource_dir = need_val(arg);
        } else if (arg == "--verbose") {
            opts.verbose = true;
        } else if (!arg.empty() && arg[0] == '-') {
            // Pass unrecognized compiler flags (e.g. -I, -D, -isystem, -include) through to Clang.
            extra_clang_args.push_back(arg);
            if ((arg == "-I" || arg == "-D" || arg == "-U" || arg == "-isystem" ||
                 arg == "-include") &&
                i + 1 < argc) {
                extra_clang_args.push_back(argv[++i]);
            }
        } else if (opts.input_path.empty()) {
            opts.input_path = arg;
        } else {
            std::cerr << "bof3_lower: unexpected positional argument: " << arg << "\n";
            return 2;
        }
    }

    if (opts.input_path.empty()) {
        PrintUsage(std::cerr);
        return 2;
    }

    bof3::LowerConfig config;
    std::string error;
    if (!opts.config_path.empty()) {
        if (!bof3::ParseLowerConfigToml(opts.config_path, config, error)) {
            std::cerr << "bof3_lower: " << error << "\n";
            return 1;
        }
    }
    if (!opts.symbols_path.empty()) {
        if (!bof3::ParseSymbolMap(opts.symbols_path, config.symbol_addresses, error)) {
            std::cerr << "bof3_lower: " << error << "\n";
            return 1;
        }
    }

    bof3::LowerResult result;
    if (!bof3::LowerTranslationUnit(opts, extra_clang_args, config, result, error)) {
        std::cerr << "bof3_lower: " << error << "\n";
        return 1;
    }

    if (!opts.emit_globals_path.empty()) {
        if (!WriteTextFile(opts.emit_globals_path, result.globals_h, error)) {
            std::cerr << "bof3_lower: " << error << "\n";
            return 1;
        }
    }

    if (opts.output_path.empty()) {
        std::cout << result.lowered_c;
    } else {
        if (!WriteTextFile(opts.output_path, result.lowered_c, error)) {
            std::cerr << "bof3_lower: " << error << "\n";
            return 1;
        }
    }

    if (opts.verbose) {
        const auto& s = result.stats;
        std::cerr << "bof3_lower: " << opts.input_path << " lowered successfully"
                  << " (lp64=" << s.lp64_rewrites << ", ptr_fields=" << s.ptr_field_decls
                  << ", ptr_reads=" << s.ptr_field_reads << ", ptr_writes=" << s.ptr_field_writes
                  << ", self_sp=" << s.self_sp_rewrites << ", int_ptr_casts=" << s.int_ptr_casts
                  << ", unaligned_r=" << s.unaligned_reads << ", unaligned_w=" << s.unaligned_writes
                  << ", indirect_calls=" << s.indirect_calls
                  << ", overlay_prefixes=" << s.overlay_prefixes
                  << ", stripped_globals=" << s.stripped_globals
                  << ", type_overrides=" << s.type_overrides << ", null_guards=" << s.null_guards
                  << ", asan_guards=" << s.asan_guards << ")\n";
    }

    return 0;
}
