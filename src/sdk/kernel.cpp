// BIOS kernel calls the game makes that PsyZ does not serve: cooperative threads, the
// stack-pointer calls and the critical-section names PsyZ prefixes.
//
// The game runs four cooperative threads (SYS_ThreadRun): OpenTh creates one, ChangeTh
// switches to it, and ChangeTh(0xFF000000) switches back to the main thread. Threads here
// are minicoro coroutines with native stacks; the PS1 stack addresses and gp the game passes
// are ignored. Coroutines only yield to their resumer, so a switch from one thread to
// another goes through the main thread, which resumes the one asked for.
#include <cstdint>
#include <cstdio>

#define MINICORO_IMPL
#define MCO_NO_MULTITHREAD
#ifdef _WIN32
// Avoid colliding with Win32's EnterCriticalSection(LPCRITICAL_SECTION) from <windows.h>.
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

constexpr std::uint32_t kThreadIdBase = 0xFF000000u;  // PsyQ: 0xFF000000 | TCB index; 0 is main
constexpr int kMaxThreads = 8;
constexpr std::size_t kStackSize = 512 * 1024;

long (*g_entry[kMaxThreads])();
mco_coro* g_coro[kMaxThreads];
bool g_open[kMaxThreads];
int g_current;  // 0: the main thread
int g_next;  // the thread a yielding coroutine asked for

void SwitchTo(int index) {
    if (index == g_current) {
        return;
    }
    if (g_current != 0) {
        g_next = index;
        mco_yield(mco_running());
        return;
    }
    while (index != 0) {
        g_current = index;
        g_next = 0;
        mco_resume(g_coro[index]);
        g_current = 0;
        index = g_next;
    }
}

// A PS1 thread entry never returns; if one does, its thread closes and main resumes.
void ThreadMain(mco_coro* co) {
    int self = static_cast<int>(reinterpret_cast<std::intptr_t>(mco_get_user_data(co)));
    g_entry[self]();
    g_open[self] = false;
    g_next = 0;
}

bool CreateThread(int index) {
    if (g_coro[index]) {
        mco_destroy(g_coro[index]);  // closed, so suspended or dead
    }
    g_coro[index] = nullptr;
    mco_desc desc = mco_desc_init(ThreadMain, kStackSize);
    desc.user_data = reinterpret_cast<void*>(static_cast<std::intptr_t>(index));
    return mco_create(&g_coro[index], &desc) == MCO_SUCCESS;
}

}  // namespace

extern "C" {

void EnterCriticalSection(void) {
    PS1_EnterCriticalSection();
}

void ExitCriticalSection(void) {
    PS1_ExitCriticalSection();
}

unsigned long OpenTh(long (*func)(), unsigned long /*sp*/, unsigned long /*gp*/) {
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
    g_open[index] = false;  // its coroutine is rebuilt by a later OpenTh, never while it runs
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

// Area_SceneDraw moves the stack into the 1 KB scratchpad for a speed-up the host does not
// need; the native stack stays.
unsigned long GetSp(void) {
    return 0;
}

unsigned long SetSp(unsigned long /*unused*/) {
    return 0;
}

}  // extern "C"
