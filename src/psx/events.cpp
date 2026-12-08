#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    long GetVideoMode(void);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr std::size_t kEventCount = 16U;
constexpr std::uint32_t kEventSlotMask = 0xFFFFU;
constexpr std::uint32_t kDescEv = 0xF1000000U;
constexpr std::uint32_t kHwVBlank = 0xF0000001U;
constexpr std::uint32_t kRCntBase = 0xF2000000U;
constexpr std::uint32_t kRCnt3 = kRCntBase | 3U;

constexpr std::uint32_t kEvSpInt = 0x0002U;
constexpr std::uint32_t kEvSpTrap = 0x1000U;
constexpr long kEvMdIntr = 0x1000;
constexpr long kEvMdNoIntr = 0x2000;
constexpr long kEvStUnused = 0x0000;
constexpr long kEvStWait = 0x1000;
constexpr long kEvStActive = 0x2000;
constexpr long kEvStAlready = 0x4000;

constexpr long kRCntMdIntr = 0x1000;
constexpr long kRCntMdSc = 0x0001;
constexpr long kModePal = 1;

constexpr std::uint32_t kSystemClockHz = 33868800U;
constexpr std::uint32_t kSystemClockDiv8 = 8U;
constexpr std::uint32_t kDotClockHz = 6711647U;
constexpr std::uint32_t kHBlankNtscHz = 15734U;
constexpr std::uint32_t kHBlankPalHz = 15625U;
constexpr std::uint32_t kMinPeriodUs = 32U;
constexpr std::int32_t kMaxCatchupUs = 200000;
constexpr std::uint32_t kScaleBase = 15625U;
constexpr std::uint32_t kScaleShift = 64U;
constexpr std::uint32_t kQ15Mul = 512U;
constexpr unsigned kQ15Shift = 15U;
constexpr std::uint32_t kDefaultTarget = 0x10000U;
constexpr std::uint64_t kNsPerUs = 1000U;

constexpr int kIrqVBlank = 0;
constexpr int kIrqDma = 3;
constexpr int kIrqRCnt0 = 4;
constexpr int kIrqRCnt2 = 6;
constexpr int kIrqCount = 11;
constexpr unsigned kIrqAll = (1U << kIrqCount) - 1U;
constexpr int kVSyncDefaultCh = 4;
constexpr std::size_t kVSyncChCount = 8U;
constexpr std::size_t kDmaChCount = 7U;
constexpr std::size_t kPendingCap = 32U;
constexpr std::size_t kPostedCap = 16U;
constexpr std::size_t kCounterCount = 3U;
constexpr std::size_t kAutoAckCount = 4U;

using EventHandlerFn = long (*)();
using CallbackFn = void (*)();

struct EventSlot
{
    long status = kEvStUnused;
    std::uint32_t desc = 0;
    std::uint32_t spec = 0;
    long mode = 0;
    EventHandlerFn handler = nullptr;
};

struct RootCounter
{
    std::uint32_t last_us = 0;
    std::uint32_t next_us = 0;
    std::uint32_t period_us = 0;
    std::uint32_t period_frac = 0;
    std::uint32_t frac_acc = 0;
    std::uint32_t clock_hz = 0;
    std::uint32_t ticks_per_us_q15 = 0;
    std::uint32_t target = 0;
    bool irq = false;
};

struct PendingEvent
{
    std::uint32_t desc = 0;
    std::uint32_t spec = 0;
};

void VSyncDispatch();

struct IrqController
{
    std::array<EventSlot, kEventCount> events{};
    std::array<RootCounter, kCounterCount> counters{};
    std::array<long, kAutoAckCount> rcnt_auto_ack = {1, 1, 1, 1};
    std::array<PendingEvent, kPendingCap> pending{};
    std::size_t pending_len = 0;
    std::array<CallbackFn, kPostedCap> posted{};
    std::size_t posted_len = 0;
    std::array<CallbackFn, kVSyncChCount> vsync_callbacks{};
    std::array<CallbackFn, kIrqCount> irq_callbacks = {VSyncDispatch};
    std::array<CallbackFn, kDmaChCount> dma_callbacks{};
    unsigned irq_mask = 1U << kIrqVBlank;
    unsigned irq_latched = 0;
    unsigned irq_saved_mask = 0;
    unsigned dma_pending = 0;
    bool callbacks_running = true;
    bool in_critical_section = false;
    bool in_interrupt = false;
    bool any_timer_active = false;
};

IrqController s_irq;

std::uint32_t NowUs()
{
    return static_cast<std::uint32_t>(SDL_GetTicksNS() / kNsPerUs);
}

bool IsDue(std::uint32_t deadline_us, std::uint32_t now_us)
{
    return static_cast<std::int32_t>(now_us - deadline_us) >= 0;
}

EventSlot* EventAt(long event)
{
    const auto slot = static_cast<std::size_t>(static_cast<std::uint32_t>(event) & kEventSlotMask);
    return slot < kEventCount ? &s_irq.events[slot] : nullptr;
}

void DeliverNow(std::uint32_t desc, std::uint32_t spec)
{
    for (EventSlot& ev : s_irq.events)
    {
        if (ev.status != kEvStActive || ev.desc != desc || ev.spec != spec)
        {
            continue;
        }
        if (ev.mode == kEvMdNoIntr)
        {
            ev.status = kEvStAlready;
        }
        else if (ev.mode == kEvMdIntr && ev.handler != nullptr)
        {
            ev.handler();
        }
    }
}

void ServiceLine(int line)
{
    s_irq.irq_latched &= ~(1U << static_cast<unsigned>(line));
    if (line == kIrqVBlank)
    {
        DeliverNow(kRCnt3, kEvSpInt);
        DeliverNow(kHwVBlank, kEvSpTrap);
    }
    else if (line >= kIrqRCnt0 && line <= kIrqRCnt2)
    {
        DeliverNow(kRCntBase + static_cast<std::uint32_t>(line - kIrqRCnt0), kEvSpInt);
    }
    else if (line == kIrqDma)
    {
        const unsigned completed = s_irq.dma_pending;
        s_irq.dma_pending = 0;
        for (std::size_t i = 0; i < kDmaChCount; ++i)
        {
            if (((completed & (1U << i)) != 0U) && s_irq.dma_callbacks[i] != nullptr)
            {
                s_irq.dma_callbacks[i]();
            }
        }
    }
    const auto idx = static_cast<std::size_t>(line);
    if (s_irq.irq_callbacks[idx] != nullptr)
    {
        s_irq.irq_callbacks[idx]();
    }
}

void DrainPosted()
{
    while (s_irq.posted_len > 0U)
    {
        const CallbackFn fn = s_irq.posted[0];
        --s_irq.posted_len;
        std::move(s_irq.posted.begin() + 1,
                  s_irq.posted.begin() + static_cast<std::ptrdiff_t>(s_irq.posted_len + 1U),
                  s_irq.posted.begin());
        if (fn != nullptr)
        {
            fn();
        }
    }
}

void ServicePending()
{
    if (s_irq.in_interrupt || s_irq.in_critical_section)
    {
        return;
    }
    s_irq.in_interrupt = true;
    for (;;)
    {
        const unsigned ready = s_irq.irq_latched & s_irq.irq_mask;
        if (ready != 0U)
        {
            int line = 0;
            while ((ready & (1U << static_cast<unsigned>(line))) == 0U)
            {
                ++line;
            }
            ServiceLine(line);
        }
        else if (s_irq.pending_len > 0U)
        {
            const PendingEvent ev = s_irq.pending[0];
            --s_irq.pending_len;
            std::move(s_irq.pending.begin() + 1,
                      s_irq.pending.begin() + static_cast<std::ptrdiff_t>(s_irq.pending_len + 1U),
                      s_irq.pending.begin());
            DeliverNow(ev.desc, ev.spec);
        }
        else if (s_irq.posted_len > 0U)
        {
            DrainPosted();
        }
        else
        {
            break;
        }
    }
    s_irq.in_interrupt = false;
}

void VSyncDispatch()
{
    for (const CallbackFn cb : s_irq.vsync_callbacks)
    {
        if (cb != nullptr)
        {
            cb();
        }
    }
}

int CounterLine(long spec)
{
    const auto index = static_cast<unsigned>(spec) & kEventSlotMask;
    if (index < kCounterCount)
    {
        return kIrqRCnt0 + static_cast<int>(index);
    }
    return index == kCounterCount ? kIrqVBlank : -1;
}

std::uint32_t CounterClock(std::size_t index, long mode)
{
    if ((mode & kRCntMdSc) != 0)
    {
        return kSystemClockHz;
    }
    if (index == 0U)
    {
        return kDotClockHz;
    }
    if (index == 1U)
    {
        return GetVideoMode() == kModePal ? kHBlankPalHz : kHBlankNtscHz;
    }
    return kSystemClockHz / kSystemClockDiv8;
}

void CounterRestart(RootCounter& counter, std::uint32_t now_us)
{
    counter.last_us = now_us;
    counter.next_us = now_us + counter.period_us;
    counter.frac_acc = 0;
}

void CounterStep(RootCounter& counter)
{
    counter.last_us = counter.next_us;
    counter.next_us += counter.period_us;
    counter.frac_acc += counter.period_frac;
    if (counter.frac_acc >= counter.clock_hz)
    {
        counter.frac_acc -= counter.clock_hz;
        ++counter.next_us;
    }
}

void ServiceSingleTimer(std::size_t idx, std::uint32_t now)
{
    RootCounter& c = s_irq.counters[idx];
    if (c.period_us == 0U || !c.irq)
    {
        return;
    }
    const int line = kIrqRCnt0 + static_cast<int>(idx);
    const unsigned bit = 1U << static_cast<unsigned>(line);
    if (static_cast<std::int32_t>(now - c.next_us) > kMaxCatchupUs)
    {
        CounterRestart(c, now);
    }
    while (IsDue(c.next_us, now))
    {
        CounterStep(c);
        if ((s_irq.irq_mask & bit) != 0U)
        {
            ServiceLine(line);
        }
        else
        {
            s_irq.irq_latched |= bit;
        }
    }
}

void ServiceTimers()
{
    if (!s_irq.any_timer_active || s_irq.in_interrupt || s_irq.in_critical_section)
    {
        return;
    }
    const std::uint32_t now = NowUs();
    s_irq.in_interrupt = true;
    for (std::size_t i = 0; i < kCounterCount; ++i)
    {
        ServiceSingleTimer(i, now);
    }
    s_irq.in_interrupt = false;
    ServicePending();
}

long SetEventStatus(long event, long status)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    if (ev->status != kEvStUnused)
    {
        ev->status = status;
    }
    return 1;
}

} // namespace

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void Psyz_KernelDmaComplete(int channel)
    {
        if (channel < 0 || std::cmp_greater_equal(channel, kDmaChCount))
        {
            return;
        }
        if (s_irq.dma_callbacks[static_cast<std::size_t>(channel)] != nullptr)
        {
            s_irq.dma_pending |= 1U << static_cast<unsigned>(channel);
            s_irq.irq_latched |= 1U << kIrqDma;
            ServicePending();
        }
    }

    void* DMACallback(int channel, void (*callback)())
    {
        if (channel < 0 || std::cmp_greater_equal(channel, kDmaChCount))
        {
            return nullptr;
        }
        const auto idx = static_cast<std::size_t>(channel);
        const CallbackFn prev = s_irq.dma_callbacks[idx];
        s_irq.dma_callbacks[idx] = callback;
        if (callback == nullptr)
        {
            s_irq.dma_pending &= ~(1U << static_cast<unsigned>(channel));
            if (s_irq.dma_pending == 0U)
            {
                s_irq.irq_latched &= ~(1U << kIrqDma);
            }
        }
        const bool any_dma =
            std::ranges::any_of(s_irq.dma_callbacks, [](CallbackFn fn) { return fn != nullptr; });
        unsigned& mask = s_irq.callbacks_running ? s_irq.irq_mask : s_irq.irq_saved_mask;
        if (any_dma || s_irq.irq_callbacks[kIrqDma] != nullptr)
        {
            mask |= 1U << kIrqDma;
        }
        else
        {
            mask &= ~(1U << kIrqDma);
        }
        ServicePending();
        return reinterpret_cast<void*>(prev);
    }

    void Psyz_KernelRaise(unsigned int desc, unsigned int spec)
    {
        if (s_irq.pending_len < kPendingCap)
        {
            s_irq.pending[s_irq.pending_len++] = PendingEvent{.desc = desc, .spec = spec};
        }
        ServicePending();
    }

    void Psyz_KernelPost(void (*fn)())
    {
        if (s_irq.posted_len < kPostedCap)
        {
            s_irq.posted[s_irq.posted_len++] = fn;
        }
        ServicePending();
    }

    void Psyz_KernelPoll(void)
    {
        ServiceTimers();
    }

    void Psyz_KernelVBlank(void)
    {
        ServiceTimers();
        s_irq.irq_latched |= 1U << kIrqVBlank;
        ServicePending();
    }

    void PS1_EnterCriticalSection(void)
    {
        s_irq.in_critical_section = true;
    }

    void PS1_ExitCriticalSection(void)
    {
        if (!s_irq.in_critical_section)
        {
            return;
        }
        s_irq.in_critical_section = false;
        ServicePending();
    }

    long OpenEvent(unsigned long desc, long spec, long mode, long (*func)())
    {
        for (std::size_t i = 0; i < kEventCount; ++i)
        {
            EventSlot& ev = s_irq.events[i];
            if (ev.status == kEvStUnused)
            {
                ev.desc = static_cast<std::uint32_t>(desc);
                ev.spec = static_cast<std::uint32_t>(spec);
                ev.mode = mode;
                ev.handler = func;
                ev.status = kEvStWait;
                return static_cast<long>(kDescEv | static_cast<std::uint32_t>(i));
            }
        }
        return -1;
    }

    long CloseEvent(long event)
    {
        EventSlot* ev = EventAt(event);
        if (ev == nullptr)
        {
            return 0;
        }
        ev->status = kEvStUnused;
        return 1;
    }

    long EnableEvent(long event)
    {
        return SetEventStatus(event, kEvStActive);
    }

    long DisableEvent(long event)
    {
        return SetEventStatus(event, kEvStWait);
    }

    long TestEvent(long event)
    {
        EventSlot* ev = EventAt(event);
        if (ev == nullptr)
        {
            return 0;
        }
        if (ev->status == kEvStAlready)
        {
            ev->status = kEvStActive;
            return 1;
        }
        ServiceTimers();
        if (ev->status == kEvStAlready)
        {
            ev->status = kEvStActive;
            return 1;
        }
        return 0;
    }

    long WaitEvent(long event)
    {
        EventSlot* ev = EventAt(event);
        if (ev == nullptr)
        {
            return 0;
        }
        if (ev->status == kEvStAlready)
        {
            ev->status = kEvStActive;
            return 1;
        }
        if (ev->status != kEvStActive)
        {
            return 0;
        }
        const bool was_crit = s_irq.in_critical_section;
        if (was_crit)
        {
            PS1_ExitCriticalSection();
        }
        ServiceTimers();
        const long ret = (ev->status == kEvStAlready) ? (ev->status = kEvStActive, 1) : 0;
        if (was_crit)
        {
            PS1_EnterCriticalSection();
        }
        return ret;
    }

    void DeliverEvent(unsigned ev1, unsigned ev2)
    {
        DeliverNow(ev1, ev2);
    }

    void UnDeliverEvent(unsigned ev1, unsigned ev2)
    {
        for (EventSlot& ev : s_irq.events)
        {
            if (ev.desc == ev1 && ev.spec == ev2 && ev.mode == kEvMdNoIntr &&
                ev.status == kEvStAlready)
            {
                ev.status = kEvStActive;
            }
        }
    }

    long SetRCnt(long spec, unsigned short target, long mode)
    {
        const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & kEventSlotMask);
        if (idx >= kCounterCount)
        {
            return 0;
        }
        RootCounter& c = s_irq.counters[idx];
        const std::uint32_t clock = CounterClock(idx, mode);
        const std::uint32_t effective_target = target != 0U ? target : kDefaultTarget;
        const std::uint32_t scaled = effective_target * kScaleBase;
        const std::uint32_t rem = (scaled % clock) * kScaleShift;
        c.clock_hz = clock;
        c.target = effective_target;
        c.period_us = ((scaled / clock) * kScaleShift) + (rem / clock);
        c.period_frac = rem % clock;
        if (c.period_us < kMinPeriodUs)
        {
            c.period_us = kMinPeriodUs;
            c.period_frac = 0;
        }
        c.ticks_per_us_q15 =
            ((clock / kScaleBase) * kQ15Mul) + (((clock % kScaleBase) * kQ15Mul) / kScaleBase);
        c.irq = (mode & kRCntMdIntr) != 0;
        CounterRestart(c, NowUs());
        s_irq.any_timer_active = true;
        return 1;
    }

    long GetRCnt(long spec)
    {
        const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & kEventSlotMask);
        if (idx >= kCounterCount)
        {
            return 0;
        }
        const RootCounter& c = s_irq.counters[idx];
        if (c.period_us == 0U)
        {
            return 0;
        }
        const std::uint32_t phase = (NowUs() - c.last_us) % c.period_us;
        const std::uint32_t ticks = (phase * c.ticks_per_us_q15) >> kQ15Shift;
        return static_cast<long>(std::min(ticks, c.target - 1U));
    }

    long ResetRCnt(long spec)
    {
        const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & kEventSlotMask);
        if (idx >= kCounterCount)
        {
            return 0;
        }
        CounterRestart(s_irq.counters[idx], NowUs());
        return 1;
    }

    long StartRCnt(long spec)
    {
        const int line = CounterLine(spec);
        if (line < 0)
        {
            return 0;
        }
        s_irq.irq_mask |= 1U << static_cast<unsigned>(line);
        ServicePending();
        return line != kIrqVBlank ? 1 : 0;
    }

    long StopRCnt(long spec)
    {
        const int line = CounterLine(spec);
        if (line < 0)
        {
            return 0;
        }
        s_irq.irq_mask &= ~(1U << static_cast<unsigned>(line));
        return 1;
    }

    long ChangeClearRCnt(long t, long flag)
    {
        if (t < 0 || std::cmp_greater_equal(t, kAutoAckCount))
        {
            return 0;
        }
        const auto idx = static_cast<std::size_t>(t);
        const long prev = s_irq.rcnt_auto_ack[idx];
        s_irq.rcnt_auto_ack[idx] = flag;
        return prev;
    }

    int VSyncCallbacks(int ch, void (*f)())
    {
        if (ch < 0 || std::cmp_greater_equal(ch, kVSyncChCount))
        {
            return 0;
        }
        const auto idx = static_cast<std::size_t>(ch);
        const CallbackFn prev = s_irq.vsync_callbacks[idx];
        s_irq.vsync_callbacks[idx] = f;
        const auto prev_addr = static_cast<int>(reinterpret_cast<std::intptr_t>(prev));
        return prev_addr;
    }

    int VSyncCallback(void (*f)())
    {
        return VSyncCallbacks(kVSyncDefaultCh, f);
    }

    void* InterruptCallback(int irq, void (*cb)())
    {
        if (irq < 0 || irq >= kIrqCount)
        {
            return nullptr;
        }
        const auto idx = static_cast<std::size_t>(irq);
        const CallbackFn prev = s_irq.irq_callbacks[idx];
        s_irq.irq_callbacks[idx] = cb;
        if (cb != nullptr)
        {
            s_irq.irq_mask |= 1U << static_cast<unsigned>(irq);
        }
        else
        {
            s_irq.irq_mask &= ~(1U << static_cast<unsigned>(irq));
        }
        ServicePending();
        return reinterpret_cast<void*>(prev);
    }

    int SetIntrMask(int mask)
    {
        const int prev = static_cast<int>(s_irq.irq_mask);
        s_irq.irq_mask = static_cast<unsigned>(mask) & kIrqAll;
        ServicePending();
        return prev;
    }

    int GetIntrMask(void)
    {
        return static_cast<int>(s_irq.irq_mask);
    }

    int ResetCallback(void)
    {
        if (s_irq.callbacks_running)
        {
            return 0;
        }
        s_irq.irq_callbacks.fill(nullptr);
        s_irq.vsync_callbacks.fill(nullptr);
        s_irq.dma_callbacks.fill(nullptr);
        s_irq.dma_pending = 0;
        s_irq.irq_callbacks[kIrqVBlank] = VSyncDispatch;
        s_irq.irq_mask = 1U << kIrqVBlank;
        s_irq.irq_latched = 0;
        s_irq.callbacks_running = true;
        return 1;
    }

    int StopCallback(void)
    {
        if (!s_irq.callbacks_running)
        {
            return 0;
        }
        s_irq.irq_saved_mask = s_irq.irq_mask;
        s_irq.irq_mask = 0;
        s_irq.irq_latched = 0;
        s_irq.dma_pending = 0;
        s_irq.callbacks_running = false;
        return 1;
    }

    int RestartCallback(void)
    {
        if (s_irq.callbacks_running)
        {
            return 0;
        }
        s_irq.irq_mask = s_irq.irq_saved_mask;
        s_irq.callbacks_running = true;
        ServicePending();
        return 1;
    }

    int CheckCallback(void)
    {
        return s_irq.in_interrupt ? 1 : 0;
    }
}
// NOLINTEND(readability-identifier-naming)
