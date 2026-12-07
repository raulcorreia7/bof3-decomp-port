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

long (*g_entry[kMaxThreads])();
mco_coro* g_coro[kMaxThreads];
bool g_open[kMaxThreads];
int g_current;
int g_next;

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

unsigned long GetSp(void) {
    return 0;
}

unsigned long SetSp([[maybe_unused]] unsigned long value) {
    return 0;
}
}
