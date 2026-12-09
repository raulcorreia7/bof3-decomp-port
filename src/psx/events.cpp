#include "psx/console.h"
#include "psx/psyq/_backend.h"

#include <cstdint>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_KernelDmaComplete(int channel)
    {
        psx::ActiveConsole()->events.DmaComplete(channel);
    }

    void* DMACallback(int channel, void (*callback)())
    {
        return psx::ActiveConsole()->events.DmaCallback(channel, callback);
    }

    void PsxBackend_KernelRaise(unsigned int desc, unsigned int spec)
    {
        psx::ActiveConsole()->events.Raise(desc, spec);
    }

    void PsxBackend_KernelPost(void (*fn)())
    {
        psx::ActiveConsole()->events.Post(fn);
    }

    void PsxBackend_KernelPoll(void)
    {
        psx::ActiveConsole()->events.Poll();
    }

    void PsxBackend_KernelVBlank(void)
    {
        psx::ActiveConsole()->events.VBlank();
    }

    void PS1_EnterCriticalSection(void)
    {
        psx::ActiveConsole()->events.EnterCriticalSection();
    }

    void PS1_ExitCriticalSection(void)
    {
        psx::ActiveConsole()->events.ExitCriticalSection();
    }

    std::int32_t OpenEvent(std::uint32_t desc, std::int32_t spec, std::int32_t mode,
                           std::int32_t (*func)())
    {
        return psx::ActiveConsole()->events.OpenEvent(desc, static_cast<std::uint32_t>(spec), mode,
                                                      func);
    }

    std::int32_t CloseEvent(std::int32_t event)
    {
        return psx::ActiveConsole()->events.CloseEvent(event);
    }

    std::int32_t EnableEvent(std::int32_t event)
    {
        return psx::ActiveConsole()->events.EnableEvent(event);
    }

    std::int32_t DisableEvent(std::int32_t event)
    {
        return psx::ActiveConsole()->events.DisableEvent(event);
    }

    std::int32_t TestEvent(std::int32_t event)
    {
        return psx::ActiveConsole()->events.TestEvent(event);
    }

    std::int32_t WaitEvent(std::int32_t event)
    {
        return psx::ActiveConsole()->events.WaitEvent(event);
    }

    void DeliverEvent(std::uint32_t ev1, std::uint32_t ev2)
    {
        psx::ActiveConsole()->events.DeliverEvent(ev1, ev2);
    }

    void UnDeliverEvent(std::uint32_t ev1, std::uint32_t ev2)
    {
        psx::ActiveConsole()->events.UnDeliverEvent(ev1, ev2);
    }

    std::int32_t SetRCnt(std::int32_t spec, std::uint16_t target, std::int32_t mode)
    {
        return psx::ActiveConsole()->events.SetRCnt(spec, target, mode);
    }

    std::int32_t GetRCnt(std::int32_t spec)
    {
        return psx::ActiveConsole()->events.GetRCnt(spec);
    }

    std::int32_t ResetRCnt(std::int32_t spec)
    {
        return psx::ActiveConsole()->events.ResetRCnt(spec);
    }

    std::int32_t StartRCnt(std::int32_t spec)
    {
        return psx::ActiveConsole()->events.StartRCnt(spec);
    }

    std::int32_t StopRCnt(std::int32_t spec)
    {
        return psx::ActiveConsole()->events.StopRCnt(spec);
    }

    std::int32_t ChangeClearRCnt(std::int32_t t, std::int32_t flag)
    {
        return psx::ActiveConsole()->events.ChangeClearRCnt(t, flag);
    }

    std::intptr_t VSyncCallbacks(int ch, void (*f)())
    {
        return psx::ActiveConsole()->events.VSyncCallbacks(ch, f);
    }

    std::intptr_t VSyncCallback(void (*f)())
    {
        return psx::ActiveConsole()->events.VSyncCallback(f);
    }

    void* InterruptCallback(int irq, void (*cb)())
    {
        return psx::ActiveConsole()->events.InterruptCallback(irq, cb);
    }

    int SetIntrMask(int mask)
    {
        return psx::ActiveConsole()->events.SetIntrMask(mask);
    }

    int GetIntrMask(void)
    {
        return psx::ActiveConsole()->events.GetIntrMask();
    }

    int ResetCallback(void)
    {
        return psx::ActiveConsole()->events.ResetCallback();
    }

    int StopCallback(void)
    {
        return psx::ActiveConsole()->events.StopCallback();
    }

    int RestartCallback(void)
    {
        return psx::ActiveConsole()->events.RestartCallback();
    }

    int CheckCallback(void)
    {
        return psx::ActiveConsole()->events.CheckCallback();
    }
}
// NOLINTEND(readability-identifier-naming)
