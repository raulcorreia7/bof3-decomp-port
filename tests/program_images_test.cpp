// The registry on two images sharing one window: find, activate, forget on overlap, the
// trap; a read through a low pointer.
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
constexpr std::uint32_t kCodeSize = 2 * kFunctionSize;
constexpr std::uint32_t kFirstWordA = 0x0000000AU;
constexpr std::uint32_t kFirstWordB = 0x0000000BU;
constexpr std::uint32_t kAssetWord = 0x0000000CU;

extern "C" int FirstA() {
    return 1;
}

extern "C" int SecondA() {
    return 2;
}

extern "C" int FirstB() {
    return 3;
}

void CheckFind(const OverlayRegistry& registry, std::span<const ProgramImage> images) {
    CHECK(registry.Find(kWindow, kFirstWordA) == images.data());
    CHECK(registry.Find(kWindow, kFirstWordB) == &images[1]);
    CHECK(registry.Find(kWindow, kAssetWord) == nullptr);
    CHECK(registry.Find(kWindow + kFunctionSize, kFirstWordA) == nullptr);
    CHECK(registry.Named("b") == &images[1] && registry.Named("c") == nullptr);
}

void CheckFirstImage(OverlayRegistry& registry, const ProgramImage& image) {
    registry.Activate(image);
    CHECK(registry.IsInstalled(image));
    CHECK(CallAt(kWindow) == 1);

    const std::uint32_t second = kWindow + kFunctionSize;
    std::memcpy(HostPointer(kTable), &second, sizeof(second));
    std::uint32_t pointer = 0;
    std::memcpy(&pointer, HostPointer(kTable), sizeof(pointer));
    CHECK(CallAt(pointer) == 2);
    CHECK(HostPointer(kWindow)[kThunkSize] == kTrapOpcode);
    CHECK(HostPointer(kWindow + kCodeSize - 1)[0] == kTrapOpcode);
}

void CheckReplacement(OverlayRegistry& registry, std::span<const ProgramImage> images) {
    registry.ForgetOverlapping(kWindow + kCodeSize, kWindow + (2 * kCodeSize));
    CHECK(registry.IsInstalled(images[0]));

    registry.ForgetOverlapping(kWindow + kCodeSize - 1, kWindow + kCodeSize);
    CHECK(!registry.IsInstalled(images[0]));
    registry.Activate(images[1]);
    CHECK(registry.IsInstalled(images[1]));
    CHECK(CallAt(kWindow) == 3);
    CHECK(registry.MissingBodies().size() == 1);

    CHECK(ExitStatusOfCall(kWindow + kMidFunction) == kUnservedExitStatus);
    CHECK(ExitStatusOfCall(kWindow + kFunctionSize) == kUnservedExitStatus);
}

void CheckForgotten(OverlayRegistry& registry, std::span<const ProgramImage> images) {
    registry.ForgetOverlapping(kWindow, kWindow + 1);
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
    const std::array functions_a = {
        ImageFunction{kWindow, kFunctionSize, "FirstA", reinterpret_cast<const void*>(&FirstA)},
        ImageFunction{kWindow + kFunctionSize, kFunctionSize, "SecondA",
                      reinterpret_cast<const void*>(&SecondA)},
    };
    const std::array functions_b = {
        ImageFunction{kWindow, kFunctionSize, "FirstB", reinterpret_cast<const void*>(&FirstB)},
        ImageFunction{kWindow + kFunctionSize, kFunctionSize, "SecondB",
                      NoBody(kWindow + kFunctionSize)},
    };
    const std::array images = {
        ProgramImage{"a", functions_a, kWindow, kFirstWordA, kWindow, kWindow + kCodeSize},
        ProgramImage{"b", functions_b, kWindow, kFirstWordB, kWindow, kWindow + kCodeSize},
    };
    OverlayRegistry registry(images, os::SetExecutable);
    CHECK(InstallCallRedirect(registry, nullptr));

    CheckFind(registry, images);
    CheckFirstImage(registry, images[0]);
    CheckReplacement(registry, images);
    CheckForgotten(registry, images);
    CheckLowRead();
}

}  // namespace bof3::test
