#include "psx/vsync.h"

#include "psx/console.h"
#include "psx/kernel.h"
#include "psx/psyq/_backend.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_KernelPoll(void);
    void PsxBackend_KernelVBlank(void);
    void PsxBackend_PadsGet(int port, char* dst, int len);
    int PsxBackend_InitPad(char* buf_a, int len_a, char* buf_b, int len_b);
}

// NOLINTEND(readability-identifier-naming)

namespace psx
{

void ResetVSyncState()
{
    ActiveConsole()->events.ResetVSyncState();
}

std::uint64_t VSyncCount()
{
    return ActiveConsole()->events.VSyncCount();
}

int PendingVBlanks()
{
    return ActiveConsole()->events.PendingVBlanks();
}

int LastYieldMode()
{
    return ActiveConsole()->events.LastYieldMode();
}

void ConsumeOneVBlank()
{
    ActiveConsole()->events.ConsumeOneVBlank();
}

void NoteGpuCycles(std::uint32_t cycles) noexcept
{
    if (HasActiveConsole())
    {
        ActiveConsole()->events.NoteGpuCycles(cycles);
    }
}

int SyntheticHBlank()
{
    return ActiveConsole()->events.SyntheticHBlank();
}

void RefreshPadBuffers()
{
    const EventKernel& events = ActiveConsole()->events;
    for (std::size_t port = 0; port < EventKernel::kPadPortCount; ++port)
    {
        char* buf = events.PadBuffer(port);
        const int len = events.PadBufferLen(port);
        if (buf != nullptr && len > 0)
        {
            PsxBackend_PadsGet(static_cast<int>(port), buf, len);
        }
    }
}

void RunKernelVBlank()
{
    PsxBackend_KernelPoll();
    PsxBackend_KernelVBlank();
}

bool ValidateVSyncSnapshot(std::span<const std::uint8_t> data) noexcept
{
    return EventKernel::ValidateVSyncSnapshot(data);
}

bool CaptureVSyncSnapshot(std::vector<std::uint8_t>& out)
{
    return ActiveConsole()->events.CaptureVSyncSnapshot(out);
}

bool RestoreVSyncSnapshot(std::span<const std::uint8_t> data)
{
    return ActiveConsole()->events.RestoreVSyncSnapshot(data);
}

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int InitPAD(char* buf_a, int len_a, char* buf_b, int len_b)
    {
        psx::ActiveConsole()->events.SetPadBuffers(buf_a, len_a, buf_b, len_b);
        return PsxBackend_InitPad(buf_a, len_a, buf_b, len_b);
    }

    int VSync(int mode)
    {
        psx::EventKernel& events = psx::ActiveConsole()->events;
        if (mode < 0)
        {
            return static_cast<int>(events.VSyncCount());
        }
        if (mode == 1)
        {
            return events.SyntheticHBlank();
        }
        PsxBackend_KernelPoll();
        const int hblank = events.SyntheticHBlank();
        events.SetPendingVBlanks(mode > 0 ? mode : 1);
        events.SetLastYieldMode(mode);
        psx::YieldAtVSync();
        return hblank;
    }

    void MyPadInit(int mode)
    {
        (void)mode;
    }

    void PsxBackend_PadsPoll(void) {}
}
// NOLINTEND(readability-identifier-naming)
