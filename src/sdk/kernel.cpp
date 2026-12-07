#include "sdk/kernel.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>

#define MINICORO_IMPL
#define MCO_NO_MULTITHREAD
#ifdef _WIN32

#define EnterCriticalSection Win32EnterCriticalSection
#endif
#include <minicoro.h>
#ifdef _WIN32
#undef EnterCriticalSection
#endif

extern "C" {
void PS1_EnterCriticalSection(void);
void PS1_ExitCriticalSection(void);
}

namespace {
constexpr std::uint32_t kThreadIdBase = 0xFF000000u;
constexpr int kMaxThreads = 8;
constexpr std::size_t kStackSize = 512 * 1024;
constexpr std::size_t kMainStackSize = 8 * 1024 * 1024;

void (*g_main)();
long (*g_entry[kMaxThreads])();
mco_coro* g_coro[kMaxThreads];
bool g_open[kMaxThreads];
int g_current;
int g_next;
bool g_at_vsync;
bof3::ProgramRunner g_program_runner;

void SwitchTo(int index) {
    if (index == g_current) {
        return;
    }
    g_next = index;
    mco_yield(mco_running());
}

void MainThread([[maybe_unused]] mco_coro* co) {
    g_main();
}

void ThreadMain(mco_coro* co) {
    int self = static_cast<int>(reinterpret_cast<std::intptr_t>(mco_get_user_data(co)));
    g_entry[self]();
    g_open[self] = false;
    g_next = 0;
}

bool CreateThread(int index) {
    if (g_coro[index]) {
        mco_destroy(g_coro[index]);
    }
    g_coro[index] = nullptr;
    mco_desc desc = mco_desc_init(ThreadMain, kStackSize);
    desc.user_data = reinterpret_cast<void*>(static_cast<std::intptr_t>(index));
    return mco_create(&g_coro[index], &desc) == MCO_SUCCESS;
}

}

namespace bof3 {
void SetProgramRunner(ProgramRunner runner) {
    g_program_runner = runner;
}

bool StartGame(void (*entry)()) {
    g_main = entry;
    mco_desc desc = mco_desc_init(MainThread, kMainStackSize);
    return mco_create(&g_coro[0], &desc) == MCO_SUCCESS;
}

bool ResumeGame() {
    for (;;) {
        g_at_vsync = false;
        g_next = g_current;
        mco_resume(g_coro[g_current]);
        if (mco_status(g_coro[0]) == MCO_DEAD) {
            return false;
        }
        if (g_at_vsync) {
            return true;
        }
        g_current = g_next;
    }
}

void YieldAtVSync() {
    g_at_vsync = true;
    mco_yield(mco_running());
}

}

extern "C" {
void EnterCriticalSection(void) {
    PS1_EnterCriticalSection();
}

void ExitCriticalSection(void) {
    PS1_ExitCriticalSection();
}

unsigned long OpenTh(long (*func)(), [[maybe_unused]] unsigned long sp,
                     [[maybe_unused]] unsigned long gp) {
    for (int i = 1; i < kMaxThreads; ++i) {
        if (g_open[i] || i == g_current) {
            continue;
        }
        g_entry[i] = func;
        if (!CreateThread(i)) {
            break;
        }
        g_open[i] = true;
        return kThreadIdBase | static_cast<unsigned long>(i);
    }
    std::fprintf(stderr, "bof3: OpenTh: no free thread\n");
    return 0xFFFFFFFFul;
}

int CloseTh(unsigned long thread) {
    unsigned index = thread & 0xFFFFu;
    if (index == 0 || index >= kMaxThreads) {
        return 0;
    }
    g_open[index] = false;
    return 1;
}

int ChangeTh(unsigned long thread) {
    unsigned index = thread & 0xFFFFu;
    if (index >= kMaxThreads || (index != 0 && !g_open[index])) {
        return 0;
    }
    SwitchTo(static_cast<int>(index));
    return 1;
}

long Exec(void* exec, [[maybe_unused]] long argc, [[maybe_unused]] char** argv) {
    constexpr std::uintptr_t kHeaderToExec = offsetof(bof3::ExecHeader, pc0);
    const auto* header = reinterpret_cast<const bof3::ExecHeader*>(
        reinterpret_cast<std::uintptr_t>(exec) - kHeaderToExec);
    if (!g_program_runner) {
        return 0;
    }
    PS1_ExitCriticalSection();
    const long status = g_program_runner(*header);
    PS1_EnterCriticalSection();
    return status;
}

unsigned long GetSp(void) {
    return 0;
}

unsigned long SetSp([[maybe_unused]] unsigned long value) {
    return 0;
}
}
