#include "diff_capture.h"

#include "core/log.h"
#include "core/platform.h"
#include "engine/images.h"
#include "engine/options.h"
#include "engine/overlay_registry.h"
#if CORE_PTR32
#include "psx/address_space.h"
#include "psx/call_hooks.h"
#include "psx/memory.h"

#include "engine/difftest.h"
#include "observe.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <vector>
#endif

#include <span>
#include <string_view>

namespace engine
{
#if CORE_PTR32
namespace
{
constexpr std::uint32_t kVersion = 1;
constexpr std::string_view kMagic = "BOF3DIFF";

struct Capture
{
    const Options* options = nullptr;
    const OverlayRegistry* registry = nullptr;
    std::uint32_t address = 0;
    std::array<std::uint32_t, kDiffArgCount> args{};
};

Capture s_capture;

void Put(std::ofstream& out, std::uint32_t word)
{
    out.write(reinterpret_cast<const char*>(&word), sizeof(word));
}

void WriteSnapshot(const char* name, std::uint32_t result)
{
    std::vector<std::uint8_t> ram(psx::HostPointer(psx::kRamBase),
                                  psx::HostPointer(psx::kRamBase) + psx::kRamSize);
    for (const ProgramImage* image : s_capture.registry->Installed())
    {
        if (image->HasCodeRange())
        {
            psx::CopyRetailCode(image->code_begin, image->code_end - image->code_begin,
                                ram.data() + (image->code_begin - psx::kRamBase));
            continue;
        }
        for (const ImageFunction& f : image->functions)
        {
            psx::CopyRetailCode(f.address, f.size, ram.data() + (f.address - psx::kRamBase));
        }
    }

    const auto path = s_capture.options->out_dir / name;
    std::ofstream out(path, std::ios::binary);
    out.write(kMagic.data(), static_cast<std::streamsize>(kMagic.size()));
    Put(out, kVersion);
    Put(out, s_capture.address);
    for (const std::uint32_t arg : s_capture.args)
    {
        Put(out, arg);
    }
    Put(out, result);
    out.write(reinterpret_cast<const char*>(ram.data()), static_cast<std::streamsize>(ram.size()));
    out.write(reinterpret_cast<const char*>(psx::HostPointer(psx::kScratchpadBase)),
              psx::kScratchpadSize);
    core::Log::Info("game", "saved the diff snapshot \"{}\"", path.string());
}

void OnEntry(const std::array<std::uint32_t, kDiffArgCount>& args)
{
    s_capture.args = args;
    WriteSnapshot("diff-before.bin", 0);
}

void OnReturn(std::uint32_t result)
{
    WriteSnapshot("diff-after.bin", result);
    ObserveFinish(kObserveReached, "diff captured");
}

}
#endif

bool ArmDiffCapture(const Options& options, std::span<const ProgramImage> images,
                    const OverlayRegistry& registry)
{
    if (options.diff_function.empty())
    {
        return true;
    }
#if !CORE_PTR32
    (void)images;
    (void)registry;
    core::Log::Error("game", "--diff is only supported on 32-bit dev builds");
    return false;
#else
    for (const ProgramImage& image : images)
    {
        for (const ImageFunction& f : image.functions)
        {
            if (f.HasBody() && options.diff_function == f.name)
            {
                s_capture = {.options = &options, .registry = &registry, .address = f.address};
                std::filesystem::create_directories(options.out_dir);
                return ArmDiff({.native = f.native,
                                .nth = options.diff_nth,
                                .set_executable = psx::SetExecutable,
                                .on_entry = OnEntry,
                                .on_return = OnReturn});
            }
        }
    }
    core::Log::Error(
        "game", "--diff names \"{}\", which is not a native game function; nothing was compared",
        options.diff_function);
    return false;
#endif
}

}
