#include "program_loader.h"

#include "core/address_space.h"
#include "core/call_hooks.h"
#include "core/log.h"
#include "core/overlay_registry.h"
#include "sdk/cd.h"
#include "sdk/kernel.h"
#include "sdk/movie.h"

#include "observe.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

extern "C" {
extern volatile std::uint32_t g_EmiBytesLeft;
extern volatile std::uint32_t g_EmiLoadArg;
extern volatile std::uint32_t g_EmiFirstWord;
extern std::uint32_t g_EmiStep;
extern std::uint32_t g_EmiEntryTypes[];
void EMI_LoadToRam(void);
void EMI_LoadCompressed(void);
}

namespace {
constexpr const char* kExecutable = "exe/slus_004_22";
constexpr const char* kLogoProgram = "exe/logo";
constexpr const char* kCopyHandler = "EMI_LoadToRam";
constexpr std::size_t kCopyEntryType = 0;
constexpr std::size_t kCompressedEntryTypes[] = {1, 2};

bof3::OverlayRegistry* g_registry;
const bof3::ProgramImage* g_entry_image;

}

extern "C" void Port_EmiLoadToRam() {
    if (g_EmiStep == 0) {
        const std::uint32_t destination = g_EmiLoadArg;
        g_registry->ForgetOverlapping(destination, destination + g_EmiBytesLeft);
        g_entry_image = g_registry->Find(destination, g_EmiFirstWord);
    }

    if (g_entry_image) {
        bof3::RouteCodeBytes(g_entry_image->code_begin, g_entry_image->code_end);
    }
    EMI_LoadToRam();
    bof3::RouteCodeBytes(0, 0);

    if (g_entry_image && g_EmiBytesLeft == 0) {
        g_registry->Activate(*g_entry_image);
        g_entry_image = nullptr;
        bof3::observe::OnImagesChanged(*g_registry);
    }
}

extern "C" void Port_EmiLoadCompressed() {
    if (g_EmiStep == 0) {
        const std::uint32_t destination = g_EmiLoadArg;
        g_registry->ForgetOverlapping(destination, destination + g_EmiFirstWord);
    }
    EMI_LoadCompressed();
}

namespace {
long RunProgram(const bof3::ExecHeader& header) {
    const bof3::ProgramImage* image = g_registry->FindProgram(header.key[0], header.pc0);
    if (!image || std::string_view(image->name) != kLogoProgram || !bof3::AttachedDisc()) {
        std::fprintf(stderr, "bof3: Exec of 0x%08X: no native replacement for that program\n",
                     header.pc0);
        return 0;
    }
    return bof3::PlayLogoMovie(*bof3::AttachedDisc()) ? 1 : 0;
}

}

namespace bof3 {
bool InstallProgramLoader(OverlayRegistry& registry) {
    g_registry = &registry;
    const ProgramImage* exe = registry.Named(kExecutable);
    if (!exe) {
        Log::Error("game", "the image table has no \"{}\"; this is not the supported disc version",
                   kExecutable);
        return false;
    }
    const auto handler = std::ranges::find_if(exe->functions, [](const ImageFunction& f) {
        return std::string_view(f.name) == kCopyHandler;
    });
    if (handler == exe->functions.end()) {
        Log::Error("game", R"("{}" has no "{}" function; this is not the supported disc version)",
                   kExecutable, kCopyHandler);
        return false;
    }

    for (const ImageFunction& f : exe->functions) {
        SaveRetailCode(f.address, HostPointer(f.address), f.size);
    }
    registry.Activate(*exe);
    const auto copy_handler = reinterpret_cast<std::uintptr_t>(&Port_EmiLoadToRam);
    WriteHook(handler->address, handler->size, reinterpret_cast<const void*>(copy_handler));
    g_EmiEntryTypes[kCopyEntryType] = static_cast<std::uint32_t>(copy_handler);
    for (const std::size_t type : kCompressedEntryTypes) {
        g_EmiEntryTypes[type] =
            static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&Port_EmiLoadCompressed));
    }
    SetProgramRunner(RunProgram);
    observe::OnImagesChanged(registry);
    return true;
}

}
