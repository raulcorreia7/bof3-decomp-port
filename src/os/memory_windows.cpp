#include "os/memory.h"

#include <cstdint>
#include <cstdio>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace bof3::os {
bool MapFixed(std::uint32_t address, std::uint32_t size, const char* what) {
    void* want = reinterpret_cast<void*>(static_cast<std::uintptr_t>(address));
    void* got = VirtualAlloc(want, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (got == want) {
        return true;
    }

    std::fprintf(stderr, "bof3: cannot map %s at 0x%08X (error %lu)\n", what, address,
                 GetLastError());
    if (got) {
        VirtualFree(got, 0, MEM_RELEASE);
    }
    return false;
}

bool SetExecutable(std::uint32_t address, std::uint32_t size, bool executable) {
    DWORD old = 0;
    return VirtualProtect(reinterpret_cast<void*>(static_cast<std::uintptr_t>(address)), size,
                          executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE, &old) != 0;
}

}
