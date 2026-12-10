#include "psx/kernel.h"

#include "psx/console.h"
#include "psx/vsync.h"

#include "core/log.h"
#include "core/raii.h"

#include <array>
#include <cstddef>
#include <cstdint>

#if defined(__SANITIZE_ADDRESS__)
#define PSX_KERNEL_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PSX_KERNEL_ASAN 1
#endif
#endif

#if defined(PSX_KERNEL_ASAN) && defined(__linux__)
#define PSX_KERNEL_USE_UCONTEXT 1
#include <memory>
#include <sanitizer/common_interface_defs.h>
#include <ucontext.h>
#include <vector>
#else
#define PSX_KERNEL_USE_UCONTEXT 0
#define MINICORO_IMPL
#define MCO_NO_MULTITHREAD
#include <minicoro.h>
#endif

namespace
{
constexpr std::uint32_t kThreadIdBase = 0xFF000000U;
constexpr std::int32_t kInvalidThreadId = -1;
constexpr std::uint32_t kThreadIndexMask = 0xFFFFU;
constexpr int kMaxThreads = 8;
constexpr std::size_t kStackSize = std::size_t{128U} * 1024U;
constexpr std::size_t kMainStackSize = std::size_t{1024U} * 1024U;

using ThreadEntryFn = std::int32_t (*)();

#if PSX_KERNEL_USE_UCONTEXT
struct Fiber
{
    ucontext_t ctx{};
    ucontext_t caller_ctx{};
    std::vector<std::byte> stack;
    void (*fn)(int) = nullptr;
    int index = 0;
    bool dead = false;
    void* caller_fake_stack = nullptr;
    const void* caller_stack_bottom = nullptr;
    std::size_t caller_stack_size = 0;
};
#endif

#if !PSX_KERNEL_USE_UCONTEXT
struct McoCoroDeleter
{
    void operator()(mco_coro* coro) const noexcept
    {
        if (coro != nullptr)
        {
            mco_destroy(coro);
        }
    }
};

using UniqueCoro = core::UniqueHandle<mco_coro, McoCoroDeleter>;
#endif

struct KernelState
{
    void (*main_fn)() = nullptr;
    std::array<ThreadEntryFn, kMaxThreads> entry{};
#if PSX_KERNEL_USE_UCONTEXT
    std::array<std::unique_ptr<Fiber>, kMaxThreads> coro{};
    Fiber* active_fiber = nullptr;
#else
    std::array<UniqueCoro, kMaxThreads> coro{};
#endif
    std::array<bool, kMaxThreads> open{};
    int current = 0;
    int next = 0;
    bool at_vsync = false;
    psx::ProgramRunner program_runner = nullptr;
};

KernelState s_kernel;

void RunThreadBody(int index)
{
    if (index == 0)
    {
        s_kernel.main_fn();
        return;
    }
    const auto self = static_cast<std::size_t>(index);
    s_kernel.entry[self]();
    s_kernel.open[self] = false;
    s_kernel.next = 0;
}

#if PSX_KERNEL_USE_UCONTEXT
void FiberTrampoline(int index)
{
    Fiber& fiber = *s_kernel.coro[static_cast<std::size_t>(index)];
    __sanitizer_finish_switch_fiber(nullptr, &fiber.caller_stack_bottom, &fiber.caller_stack_size);
    fiber.fn(fiber.index);
    fiber.dead = true;
    __sanitizer_start_switch_fiber(nullptr, fiber.caller_stack_bottom, fiber.caller_stack_size);
    setcontext(&fiber.caller_ctx);
}

bool CreateFiber(int index, std::size_t stack_size)
{
    const auto slot = static_cast<std::size_t>(index);
    auto fiber = std::make_unique<Fiber>();
    fiber->stack.resize(stack_size);
    fiber->fn = RunThreadBody;
    fiber->index = index;
    if (getcontext(&fiber->ctx) != 0)
    {
        return false;
    }
    fiber->ctx.uc_stack.ss_sp = fiber->stack.data();
    fiber->ctx.uc_stack.ss_size = fiber->stack.size();
    fiber->ctx.uc_link = nullptr;
    makecontext(&fiber->ctx, reinterpret_cast<void (*)()>(FiberTrampoline), 1, index);
    s_kernel.coro[slot] = std::move(fiber);
    return true;
}

void DestroyFiber(std::size_t slot)
{
    s_kernel.coro[slot].reset();
}

void ResumeActiveFiber(std::size_t slot)
{
    Fiber& fiber = *s_kernel.coro[slot];
    if (fiber.dead)
    {
        return;
    }
    s_kernel.active_fiber = &fiber;
    __sanitizer_start_switch_fiber(&fiber.caller_fake_stack, fiber.stack.data(),
                                   fiber.stack.size());
    swapcontext(&fiber.caller_ctx, &fiber.ctx);
    s_kernel.active_fiber = nullptr;
    __sanitizer_finish_switch_fiber(fiber.caller_fake_stack, nullptr, nullptr);
}

void YieldCurrentFiber()
{
    Fiber& fiber = *s_kernel.active_fiber;
    void* fiber_fake_stack = nullptr;
    __sanitizer_start_switch_fiber(&fiber_fake_stack, fiber.caller_stack_bottom,
                                   fiber.caller_stack_size);
    swapcontext(&fiber.ctx, &fiber.caller_ctx);
    __sanitizer_finish_switch_fiber(fiber_fake_stack, &fiber.caller_stack_bottom,
                                    &fiber.caller_stack_size);
}

bool IsMainFiberDead()
{
    return s_kernel.coro[0] == nullptr || s_kernel.coro[0]->dead;
}
#else
void MinicoroEntry(mco_coro* co)
{
    const auto index = static_cast<int>(reinterpret_cast<std::intptr_t>(mco_get_user_data(co)));
    RunThreadBody(index);
}

bool CreateFiber(int index, std::size_t stack_size)
{
    const auto slot = static_cast<std::size_t>(index);
    s_kernel.coro[slot].reset();
    mco_desc desc = mco_desc_init(MinicoroEntry, stack_size);
    desc.user_data = reinterpret_cast<void*>(static_cast<std::intptr_t>(index));
    mco_coro* raw = nullptr;
    if (mco_create(&raw, &desc) != MCO_SUCCESS)
    {
        return false;
    }
    s_kernel.coro[slot].reset(raw);
    return true;
}

void DestroyFiber(std::size_t slot)
{
    s_kernel.coro[slot].reset();
}

void ResumeActiveFiber(std::size_t slot)
{
    mco_resume(s_kernel.coro[slot].get());
}

void YieldCurrentFiber()
{
    mco_yield(mco_running());
}

bool IsMainFiberDead()
{
    return mco_status(s_kernel.coro[0].get()) == MCO_DEAD;
}
#endif

void SwitchTo(int index)
{
    if (index == s_kernel.current)
    {
        return;
    }
    s_kernel.next = index;
    YieldCurrentFiber();
}

}

namespace psx
{
void SetProgramRunner(ProgramRunner runner)
{
    s_kernel.program_runner = runner;
}

bool StartGame(void (*entry)())
{
    ShutdownKernel();
    s_kernel.main_fn = entry;
    return CreateFiber(0, kMainStackSize);
}

void ShutdownKernel()
{
    for (std::size_t i = 0; i < s_kernel.coro.size(); ++i)
    {
        DestroyFiber(i);
        s_kernel.open[i] = false;
        s_kernel.entry[i] = nullptr;
    }
#if PSX_KERNEL_USE_UCONTEXT
    s_kernel.active_fiber = nullptr;
#endif
    s_kernel.current = 0;
    s_kernel.next = 0;
    s_kernel.at_vsync = false;
}

bool ResumeGame()
{
    for (;;)
    {
        s_kernel.at_vsync = false;
        s_kernel.next = s_kernel.current;
        ResumeActiveFiber(static_cast<std::size_t>(s_kernel.current));
        if (IsMainFiberDead())
        {
            return false;
        }
        if (s_kernel.at_vsync)
        {
            return true;
        }
        s_kernel.current = s_kernel.next;
    }
}

void YieldAtVSync()
{
    s_kernel.at_vsync = true;
    YieldCurrentFiber();
}

void YieldOneVBlank()
{
    EventKernel& events = ActiveConsole()->events;
    events.SetPendingVBlanks(1);
    events.SetLastYieldMode(0);
    YieldAtVSync();
}

bool IsInGameFiber() noexcept
{
#if PSX_KERNEL_USE_UCONTEXT
    return s_kernel.active_fiber != nullptr;
#else
    return mco_running() != nullptr;
#endif
}

int ActiveThreadIndex()
{
    return s_kernel.current;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::int32_t OpenTh(std::int32_t (*func)(), [[maybe_unused]] std::uint32_t sp,
                        [[maybe_unused]] std::uint32_t gp)
    {
        for (int i = 1; i < kMaxThreads; ++i)
        {
            const auto slot = static_cast<std::size_t>(i);
            if (s_kernel.open[slot] || i == s_kernel.current)
            {
                continue;
            }
            s_kernel.entry[slot] = func;
            if (!CreateFiber(i, kStackSize))
            {
                break;
            }
            s_kernel.open[slot] = true;
            return static_cast<std::int32_t>(kThreadIdBase | static_cast<std::uint32_t>(i));
        }
        core::Log::Warn(
            "game", "the game asked for a thread but all of them are in use; the request failed");
        return kInvalidThreadId;
    }

    std::int32_t CloseTh(std::int32_t thread)
    {
        const auto index =
            static_cast<std::size_t>(static_cast<std::uint32_t>(thread) & kThreadIndexMask);
        if (index == 0 || index >= kMaxThreads)
        {
            return 0;
        }
        s_kernel.open[index] = false;
        return 1;
    }

    std::int32_t ChangeTh(std::int32_t thread)
    {
        const auto index =
            static_cast<std::size_t>(static_cast<std::uint32_t>(thread) & kThreadIndexMask);
        if (index >= kMaxThreads || (index != 0 && !s_kernel.open[index]))
        {
            return 0;
        }
        SwitchTo(static_cast<int>(index));
        return 1;
    }

    std::int32_t Exec(void* exec, [[maybe_unused]] std::int32_t argc, [[maybe_unused]] char** argv)
    {
        constexpr std::uintptr_t kHeaderToExec = offsetof(psx::ExecHeader, pc0);
        const auto* header = reinterpret_cast<const psx::ExecHeader*>(
            reinterpret_cast<std::uintptr_t>(exec) - kHeaderToExec);
        if (s_kernel.program_runner == nullptr)
        {
            return 0;
        }
        return static_cast<std::int32_t>(s_kernel.program_runner(*header));
    }

    std::uint32_t GetSp(void)
    {
        return 0;
    }

    std::uint32_t SetSp([[maybe_unused]] std::uint32_t value)
    {
        return 0;
    }

    void FlushCache(void) {}
}
// NOLINTEND(readability-identifier-naming)
