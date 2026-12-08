#include "psx/console.h"

#include <cstdint>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void Psyz_KernelDmaComplete(int channel)
    {
        psx::ActiveConsole()->events.DmaComplete(channel);
    }

    void* DMACallback(int channel, void (*callback)())
    {
        return psx::ActiveConsole()->events.DmaCallback(channel, callback);
    }

    void Psyz_KernelRaise(unsigned int desc, unsigned int spec)
    {
        psx::ActiveConsole()->events.Raise(desc, spec);
    }

    void Psyz_KernelPost(void (*fn)())
    {
        psx::ActiveConsole()->events.Post(fn);
    }

    void Psyz_KernelPoll(void)
    {
        psx::ActiveConsole()->events.Poll();
    }

    void Psyz_KernelVBlank(void)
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

    long OpenEvent(unsigned long desc, long spec, long mode, long (*func)())
    {
        return psx::ActiveConsole()->events.OpenEvent(static_cast<std::uint32_t>(desc),
                                                      static_cast<std::uint32_t>(spec), mode, func);
    }

    long CloseEvent(long event)
    {
        return psx::ActiveConsole()->events.CloseEvent(event);
    }

    long EnableEvent(long event)
    {
        return psx::ActiveConsole()->events.EnableEvent(event);
    }

    long DisableEvent(long event)
    {
        return psx::ActiveConsole()->events.DisableEvent(event);
    }

    long TestEvent(long event)
    {
        return psx::ActiveConsole()->events.TestEvent(event);
    }

    long WaitEvent(long event)
    {
        return psx::ActiveConsole()->events.WaitEvent(event);
    }

    void DeliverEvent(unsigned ev1, unsigned ev2)
    {
        psx::ActiveConsole()->events.DeliverEvent(ev1, ev2);
    }

    void UnDeliverEvent(unsigned ev1, unsigned ev2)
    {
        psx::ActiveConsole()->events.UnDeliverEvent(ev1, ev2);
    }

    long SetRCnt(long spec, unsigned short target, long mode)
    {
        return psx::ActiveConsole()->events.SetRCnt(spec, target, mode);
    }

    long GetRCnt(long spec)
    {
        return psx::ActiveConsole()->events.GetRCnt(spec);
    }

    long ResetRCnt(long spec)
    {
        return psx::ActiveConsole()->events.ResetRCnt(spec);
    }

    long StartRCnt(long spec)
    {
        return psx::ActiveConsole()->events.StartRCnt(spec);
    }

    long StopRCnt(long spec)
    {
        return psx::ActiveConsole()->events.StopRCnt(spec);
    }

    long ChangeClearRCnt(long t, long flag)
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
