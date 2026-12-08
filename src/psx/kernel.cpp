#include "psx/kernel.h"

#include "base/log.h"

#include <array>
#include <cstddef>
#include <cstdint>

#define MINICORO_IMPL
#define MCO_NO_MULTITHREAD
#ifdef _WIN32
#define EnterCriticalSection Win32EnterCriticalSection
#endif
#include <minicoro.h>
#ifdef _WIN32
#undef EnterCriticalSection
#endif

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PS1_EnterCriticalSection(void);
    void PS1_ExitCriticalSection(void);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr std::uint32_t kThreadIdBase = 0xFF000000U;
constexpr std::int32_t kInvalidThreadId = -1;
constexpr std::uint32_t kThreadIndexMask = 0xFFFFU;
constexpr int kMaxThreads = 8;
constexpr std::size_t kStackSize = std::size_t{512U} * 1024U;
constexpr std::size_t kMainStackSize = std::size_t{8U} * 1024U * 1024U;

using ThreadEntryFn = std::int32_t (*)();

struct KernelState
{
    void (*main_fn)() = nullptr;
    std::array<ThreadEntryFn, kMaxThreads> entry{};
    std::array<mco_coro*, kMaxThreads> coro{};
    std::array<bool, kMaxThreads> open{};
    int current = 0;
    int next = 0;
    bool at_vsync = false;
    bof3::ProgramRunner program_runner = nullptr;
};

KernelState s_kernel;

void SwitchTo(int index)
{
    if (index == s_kernel.current)
    {
        return;
    }
    s_kernel.next = index;
    mco_yield(mco_running());
}

void MainThread([[maybe_unused]] mco_coro* co)
{
    s_kernel.main_fn();
}

void ThreadMain(mco_coro* co)
{
    const auto self =
        static_cast<std::size_t>(reinterpret_cast<std::intptr_t>(mco_get_user_data(co)));
    s_kernel.entry[self]();
    s_kernel.open[self] = false;
    s_kernel.next = 0;
}

bool CreateThread(int index)
{
    const auto slot = static_cast<std::size_t>(index);
    if (s_kernel.coro[slot] != nullptr)
    {
        mco_destroy(s_kernel.coro[slot]);
    }
    s_kernel.coro[slot] = nullptr;
    mco_desc desc = mco_desc_init(ThreadMain, kStackSize);
    desc.user_data = reinterpret_cast<void*>(static_cast<std::intptr_t>(index));
    return mco_create(&s_kernel.coro[slot], &desc) == MCO_SUCCESS;
}

}

namespace bof3
{
void SetProgramRunner(ProgramRunner runner)
{
    s_kernel.program_runner = runner;
}

bool StartGame(void (*entry)())
{
    ShutdownKernel();
    s_kernel.main_fn = entry;
    mco_desc desc = mco_desc_init(MainThread, kMainStackSize);
    return mco_create(s_kernel.coro.data(), &desc) == MCO_SUCCESS;
}

void ShutdownKernel()
{
    for (std::size_t i = 0; i < s_kernel.coro.size(); ++i)
    {
        if (s_kernel.coro[i] != nullptr)
        {
            mco_destroy(s_kernel.coro[i]);
            s_kernel.coro[i] = nullptr;
        }
        s_kernel.open[i] = false;
        s_kernel.entry[i] = nullptr;
    }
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
        mco_resume(s_kernel.coro[static_cast<std::size_t>(s_kernel.current)]);
        if (mco_status(s_kernel.coro[0]) == MCO_DEAD)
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
    mco_yield(mco_running());
}

int ActiveThreadIndex()
{
    return s_kernel.current;
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void EnterCriticalSection(void)
    {
        PS1_EnterCriticalSection();
    }

    void ExitCriticalSection(void)
    {
        PS1_ExitCriticalSection();
    }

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
            if (!CreateThread(i))
            {
                break;
            }
            s_kernel.open[slot] = true;
            return static_cast<std::int32_t>(kThreadIdBase | static_cast<std::uint32_t>(i));
        }
        bof3::Log::Warn(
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
        constexpr std::uintptr_t kHeaderToExec = offsetof(bof3::ExecHeader, pc0);
        const auto* header = reinterpret_cast<const bof3::ExecHeader*>(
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
