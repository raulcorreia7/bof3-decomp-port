// Synthetic program images: calls through PS1 addresses.
#include "images.h"

#include <cstdint>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace bof3::test {

const void* NoBody(std::uint32_t address) {
    return reinterpret_cast<const void*>(static_cast<std::uintptr_t>(address));
}

int CallAt(std::uint32_t address) {
    return reinterpret_cast<int (*)()>(static_cast<std::uintptr_t>(address))();
}

int ExitStatusOfCall(std::uint32_t address) {
    const pid_t child = fork();
    if (child == 0) {
        const int null = open("/dev/null", O_WRONLY);
        dup2(null, STDERR_FILENO);
        CallAt(address);
        _exit(0);
    }

    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

}  // namespace bof3::test
