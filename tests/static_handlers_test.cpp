// An overlay whose retail handler table points at file-local (static) functions: the thunks
// reach them through the table, though no other unit can name them.
#include "core/address_space.h"
#include "core/overlay_registry.h"
#include "os/memory.h"

#include "check.h"
#include "images.h"

#include <array>
#include <cstdint>
#include <cstring>

namespace bof3::test {

namespace {

constexpr std::uint32_t kHandlerWindow = kWindow + 0x10000U;
constexpr std::uint32_t kHandlerTable = kHandlerWindow + 0x8000U;
constexpr std::uint32_t kHandlerCount = 3;

// The overlay's handlers, as `static` in its unit.
int Idle() {
    return 10;
}

int Walk() {
    return 11;
}

int Talk() {
    return 12;
}

// Calls handler `state` the way the game does: through the table in retail data.
int Dispatch(std::uint32_t state) {
    std::uint32_t handler = 0;
    std::memcpy(&handler, HostPointer(kHandlerTable + (state * sizeof(handler))), sizeof(handler));
    return CallAt(handler);
}

}  // namespace

void TestStaticHandlers() {
    const std::array functions = {
        ImageFunction{kHandlerWindow, kFunctionSize, "Idle", reinterpret_cast<const void*>(&Idle)},
        ImageFunction{kHandlerWindow + kFunctionSize, kFunctionSize, "Walk",
                      reinterpret_cast<const void*>(&Walk)},
        ImageFunction{kHandlerWindow + (2 * kFunctionSize), kFunctionSize, "Talk",
                      reinterpret_cast<const void*>(&Talk)},
    };
    const std::array images = {ProgramImage{"handlers", functions, kHandlerWindow, 0,
                                            kHandlerWindow,
                                            kHandlerWindow + (kHandlerCount * kFunctionSize)}};
    OverlayRegistry registry(images, os::SetExecutable);
    std::array<std::uint32_t, kHandlerCount> table{};
    for (std::uint32_t i = 0; i < kHandlerCount; ++i) {
        table[i] = kHandlerWindow + (i * kFunctionSize);
    }
    std::memcpy(HostPointer(kHandlerTable), table.data(), sizeof(table));

    registry.Activate(images[0]);
    CHECK(Dispatch(0) == 10 && Dispatch(1) == 11 && Dispatch(2) == 12);
}

}  // namespace bof3::test
