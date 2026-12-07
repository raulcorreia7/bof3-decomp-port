// Snapshots for the differential test: RAM with the retail code under the hooks put back, the
// scratchpad, the PS1 arguments and the native result.
#include "diff_capture.h"

#include "core/address_space.h"
#include "core/call_hooks.h"
#include "core/options.h"
#include "core/overlay_registry.h"
#include "dev/difftest.h"
#include "os/memory.h"

#include "observe.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <string_view>
#include <vector>

namespace bof3 {

namespace {

constexpr std::uint32_t kVersion = 1;
constexpr std::string_view kMagic = "BOF3DIFF";

struct Capture {
    const Options* options = nullptr;
    const OverlayRegistry* registry = nullptr;
    std::uint32_t address = 0;
    std::array<std::uint32_t, 4> args{};
};

Capture g_capture;

void Put(std::ofstream& out, std::uint32_t word) {
    out.write(reinterpret_cast<const char*>(&word), sizeof(word));
}

// Header, RAM (2 MB, retail code under every installed hook), scratchpad (1 KB).
void WriteSnapshot(const char* name, std::uint32_t result) {
    std::vector<std::uint8_t> ram(HostPointer(kRamBase), HostPointer(kRamBase) + kRamSize);
    for (const ProgramImage* image : g_capture.registry->Installed()) {
        if (image->HasCodeRange()) {
            CopyRetailCode(image->code_begin, image->code_end - image->code_begin,
                           ram.data() + (image->code_begin - kRamBase));
            continue;
        }
        for (const ImageFunction& f : image->functions) {
            CopyRetailCode(f.address, f.size, ram.data() + (f.address - kRamBase));
        }
    }

    const auto path = g_capture.options->out_dir / name;
    std::ofstream out(path, std::ios::binary);
    out.write(kMagic.data(), static_cast<std::streamsize>(kMagic.size()));
    Put(out, kVersion);
    Put(out, g_capture.address);
    for (const std::uint32_t arg : g_capture.args) {
        Put(out, arg);
    }
    Put(out, result);
    out.write(reinterpret_cast<const char*>(ram.data()), static_cast<std::streamsize>(ram.size()));
    out.write(reinterpret_cast<const char*>(HostPointer(kScratchpadBase)), kScratchpadSize);
    std::fprintf(stderr, "bof3: diff snapshot %s\n", path.string().c_str());
}

void OnEntry(const std::array<std::uint32_t, 4>& args) {
    g_capture.args = args;
    WriteSnapshot("diff-before.bin", 0);
}

void OnReturn(std::uint32_t result) {
    WriteSnapshot("diff-after.bin", result);
    observe::Finish(observe::kReached, "diff captured");
}

}  // namespace

bool ArmDiffCapture(const Options& options, std::span<const ProgramImage> images,
                    const OverlayRegistry& registry) {
    if (options.diff_function.empty()) {
        return true;
    }
    for (const ProgramImage& image : images) {
        for (const ImageFunction& f : image.functions) {
            if (f.HasBody() && options.diff_function == f.name) {
                g_capture = {.options = &options, .registry = &registry, .address = f.address};
                std::filesystem::create_directories(options.out_dir);
                return dev::ArmDiff({.native = f.native,
                                     .nth = options.diff_nth,
                                     .set_executable = os::SetExecutable,
                                     .on_entry = OnEntry,
                                     .on_return = OnReturn});
            }
        }
    }
    std::fprintf(stderr, "bof3: --diff: no native function named %s\n",
                 options.diff_function.c_str());
    return false;
}

}  // namespace bof3
