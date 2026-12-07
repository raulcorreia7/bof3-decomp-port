// The registry on two images sharing one window: install, replace, the trap, a wrong image;
// a read through a low pointer.
#include "core/address_space.h"
#include "core/call_hooks.h"
#include "core/overlay_registry.h"
#include "dev/call_redirect.h"
#include "os/memory.h"

#include "check.h"
#include "images.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <span>

namespace bof3::test {

namespace {

constexpr std::uint32_t kTable = 0x80120000U;  // a retail table of code addresses
constexpr std::uint32_t kMidFunction = 8;

extern "C" int FirstA() {
    return 1;
}

extern "C" int SecondA() {
    return 2;
}

extern "C" int FirstB() {
    return 3;
}

// Image A lands: calls through its retail addresses reach the native bodies.
void CheckFirstImage(OverlayRegistry& registry, const ProgramImage& image) {
    Load(RetailCode(0x10, 2));
    CHECK(registry.Refresh() == 1);
    CHECK(registry.IsInstalled(image));
    CHECK(CallAt(kWindow) == 1);

    const std::uint32_t second = kWindow + kFunctionSize;
    std::memcpy(HostPointer(kTable), &second, sizeof(second));
    std::uint32_t pointer = 0;
    std::memcpy(&pointer, HostPointer(kTable), sizeof(pointer));
    CHECK(CallAt(pointer) == 2);
    CHECK(HostPointer(kWindow)[kThunkSize] == kTrapOpcode);
}

// Image B replaces A in the same window; its function with no body traps.
void CheckReplacement(OverlayRegistry& registry, std::span<const ProgramImage> images) {
    Load(RetailCode(0x80, 2));
    CHECK(registry.Refresh() == 1);
    CHECK(!registry.IsInstalled(images[0]));
    CHECK(registry.IsInstalled(images[1]));
    CHECK(CallAt(kWindow) == 3);
    CHECK(registry.MissingBodies().size() == 1);

    CHECK(ExitStatusOfCall(kWindow + kMidFunction) == kUnservedExitStatus);
    CHECK(ExitStatusOfCall(kWindow + kFunctionSize) == kUnservedExitStatus);
}

// Bytes that are neither image: nothing is installed, and a call stops the process.
void CheckWrongImage(OverlayRegistry& registry, std::span<const ProgramImage> images) {
    auto wrong = RetailCode(0x10, 2);
    wrong.back() ^= 0xFF;
    Load(wrong);
    CHECK(registry.Refresh() == 0);
    CHECK(!registry.IsInstalled(images[0]) && !registry.IsInstalled(images[1]));
    CHECK(ExitStatusOfCall(kWindow) == kUnservedExitStatus);
}

// Reads through `p` and reports the pointer as the code holds it afterwards.
[[gnu::noinline]] std::uint32_t ReadThrough(const volatile std::uint32_t* p,
                                            std::uintptr_t& after) {
    const std::uint32_t value = *p;
    after = reinterpret_cast<std::uintptr_t>(p);
    return value;
}

// A read through a low pointer returns the KSEG0 word and leaves the pointer as it was.
void CheckLowRead() {
    constexpr std::uint32_t kLow = 0x30U;
    constexpr std::uint32_t kWord = 0x12345678U;
    std::memcpy(HostPointer(kRamBase + kLow), &kWord, sizeof(kWord));
    volatile std::uintptr_t low = kLow;
    std::uintptr_t after = 0;
    CHECK(ReadThrough(reinterpret_cast<const volatile std::uint32_t*>(low), after) == kWord);
    CHECK(after == kLow);
}

}  // namespace

void TestProgramImages() {
    const auto code_a = RetailCode(0x10, 2);
    const auto code_b = RetailCode(0x80, 2);
    const std::array functions_a = {
        ImageFunction{kWindow, kFunctionSize, HashOf(code_a, 0), "FirstA",
                      reinterpret_cast<const void*>(&FirstA)},
        ImageFunction{kWindow + kFunctionSize, kFunctionSize, HashOf(code_a, 1), "SecondA",
                      reinterpret_cast<const void*>(&SecondA)},
    };
    const std::array functions_b = {
        ImageFunction{kWindow, kFunctionSize, HashOf(code_b, 0), "FirstB",
                      reinterpret_cast<const void*>(&FirstB)},
        ImageFunction{kWindow + kFunctionSize, kFunctionSize, HashOf(code_b, 1), "SecondB",
                      NoBody(kWindow + kFunctionSize)},
    };
    const std::array images = {ProgramImage{"a", functions_a}, ProgramImage{"b", functions_b}};
    OverlayRegistry registry(images, os::SetExecutable);
    CHECK(InstallCallRedirect(registry, nullptr));

    CHECK(registry.Refresh() == 0);
    CheckFirstImage(registry, images[0]);
    CheckReplacement(registry, images);
    CheckWrongImage(registry, images);
    CheckLowRead();
}

}  // namespace bof3::test
