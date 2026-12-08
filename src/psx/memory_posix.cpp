#include "psx/memory.h"

#include "core/log.h"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <sys/mman.h>

namespace psx
{
namespace
{
constexpr std::uint32_t kPage = 0x1000U;

}

bool MapFixed(std::uint32_t address, std::uint32_t size, const char* what)
{
    void* want = reinterpret_cast<void*>(static_cast<std::uintptr_t>(address));
    void* got = mmap(want, size, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (got == want)
    {
        return true;
    }

    core::Log::Error(
        "system",
        "cannot reserve {} bytes for \"{}\" at 0x{:08X}: {}; close other programs and start again",
        size, what, address, got == MAP_FAILED ? std::strerror(errno) : "the range is taken");
    if (got != MAP_FAILED)
    {
        munmap(got, size);
    }
    return false;
}

bool SetExecutable(std::uint32_t address, std::uint32_t size, bool executable)
{
    const std::uint32_t first = address & ~(kPage - 1);
    const std::uint32_t end = (address + size + kPage - 1) & ~(kPage - 1);
    const int prot = PROT_READ | PROT_WRITE | (executable ? PROT_EXEC : 0);
    return mprotect(reinterpret_cast<void*>(static_cast<std::uintptr_t>(first)), end - first,
                    prot) == 0;
}

}
