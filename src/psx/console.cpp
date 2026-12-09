#include "psx/console.h"

#include "psx/address_space.h"
#include "psx/arena.h"
#include "psx/vsync.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace psx
{
namespace
{
constexpr std::uint32_t kEventSlotMask = 0xFFFFU;
constexpr std::uint32_t kDescEv = 0xF1000000U;
constexpr std::uint32_t kHwVBlank = 0xF0000001U;
constexpr std::uint32_t kRCntBase = 0xF2000000U;
constexpr std::uint32_t kRCnt3 = kRCntBase | 3U;

constexpr std::uint32_t kEvSpInt = 0x0002U;
constexpr std::uint32_t kEvSpTrap = 0x1000U;
constexpr std::int32_t kEvMdIntr = 0x1000;
constexpr std::int32_t kEvMdNoIntr = 0x2000;
constexpr std::int32_t kEvStUnused = 0x0000;
constexpr std::int32_t kEvStWait = 0x1000;
constexpr std::int32_t kEvStActive = 0x2000;
constexpr std::int32_t kEvStAlready = 0x4000;

constexpr std::int32_t kRCntMdIntr = 0x1000;
constexpr std::int32_t kRCntMdSc = 0x0001;
constexpr std::int32_t kModePal = 1;

constexpr std::uint32_t kSystemClockHz = 33868800U;
constexpr std::uint32_t kSystemClockDiv8 = 8U;
constexpr std::uint32_t kDotClockHz = 6711647U;
constexpr std::uint32_t kHBlankNtscHz = 15734U;
constexpr std::uint32_t kHBlankPalHz = 15625U;
constexpr std::uint32_t kMinPeriodUs = 32U;
constexpr std::int32_t kMaxCatchupUs = 200000;
constexpr std::uint64_t kPalVBlankUs = 20000U;
constexpr std::uint64_t kNtscVBlankUsNum = 1001000U;
constexpr std::uint64_t kNtscVBlankUsDen = 60U;
constexpr std::uint32_t kScaleBase = 15625U;
constexpr std::uint32_t kScaleShift = 64U;
constexpr std::uint32_t kQ15Mul = 512U;
constexpr unsigned kQ15Shift = 15U;
constexpr std::uint32_t kDefaultTarget = 0x10000U;

constexpr int kIrqVBlank = 0;
constexpr int kIrqDma = 3;
constexpr int kIrqRCnt0 = 4;
constexpr int kIrqRCnt2 = 6;
constexpr unsigned kIrqAll = (1U << EventKernel::kIrqCount) - 1U;
constexpr int kVSyncDefaultCh = 4;

constexpr int kBaseHBlankLine = 0x20;
constexpr int kHBlankStep = 0x10;
constexpr int kMaxHBlankLine = 0xC0;

bool IsDue(std::uint32_t deadline_us, std::uint32_t now_us)
{
    return static_cast<std::int32_t>(now_us - deadline_us) >= 0;
}

int CounterLine(std::int32_t spec)
{
    const auto index = static_cast<unsigned>(spec) & kEventSlotMask;
    if (index < EventKernel::kCounterCount)
    {
        return kIrqRCnt0 + static_cast<int>(index);
    }
    return index == EventKernel::kCounterCount ? kIrqVBlank : -1;
}

Console* s_active_console = nullptr;

Console& DefaultConsole()
{
    static Console s_default_console;
    return s_default_console;
}

} // namespace

std::uint32_t EventKernel::NowUs() const
{
    const bool pal = m_video_mode != nullptr && m_video_mode() == kModePal;
    return static_cast<std::uint32_t>(pal ? m_vsync_count * kPalVBlankUs
                                          : m_vsync_count * kNtscVBlankUsNum / kNtscVBlankUsDen);
}

void EventKernel::Reset()
{
    const VideoModeFn saved_video = m_video_mode;
    *this = EventKernel{};
    m_video_mode = saved_video;
}

void EventKernel::ResetVSyncState()
{
    m_vsync_count = 0;
    m_pending_vblanks = 0;
    m_hblank_queries = 0;
    m_last_yield_mode = 0;
}

void EventKernel::ConsumeOneVBlank() noexcept
{
    ++m_vsync_count;
    m_hblank_queries = 0;
    if (m_pending_vblanks > 0)
    {
        --m_pending_vblanks;
    }
}

int EventKernel::SyntheticHBlank() noexcept
{
    const int line = kBaseHBlankLine + (m_hblank_queries * kHBlankStep);
    ++m_hblank_queries;
    return std::min(line, kMaxHBlankLine);
}

void EventKernel::SetPadBuffers(char* buf_a, int len_a, char* buf_b, int len_b) noexcept
{
    m_pad_buffers = {buf_a, buf_b};
    m_pad_lens = {len_a, len_b};
}

EventKernel::EventSlot* EventKernel::EventAt(std::int32_t event)
{
    const auto slot = static_cast<std::size_t>(static_cast<std::uint32_t>(event) & kEventSlotMask);
    return slot < kEventCount ? &m_events[slot] : nullptr;
}

std::int32_t EventKernel::SetEventStatus(std::int32_t event, std::int32_t status)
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

void EventKernel::DeliverNow(std::uint32_t desc, std::uint32_t spec)
{
    for (EventSlot& ev : m_events)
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

void EventKernel::DispatchVSyncCallbacks()
{
    for (const CallbackFn cb : m_vsync_callbacks)
    {
        if (cb != nullptr)
        {
            cb();
        }
    }
}

void EventKernel::DispatchDmaCallbacks()
{
    const unsigned completed = m_dma_pending;
    m_dma_pending = 0;
    for (std::size_t i = 0; i < kDmaChCount; ++i)
    {
        const CallbackFn cb = m_dma_callbacks[i];
        if (((completed & (1U << i)) != 0U) && cb != nullptr)
        {
            cb();
        }
    }
}

void EventKernel::ServiceLine(int line)
{
    m_irq_latched &= ~(1U << static_cast<unsigned>(line));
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
        DispatchDmaCallbacks();
    }
    const auto idx = static_cast<std::size_t>(line);
    const CallbackFn irq_cb = m_irq_callbacks[idx];
    if (line == kIrqVBlank && m_default_vsync_dispatch)
    {
        DispatchVSyncCallbacks();
        return;
    }
    if (irq_cb != nullptr)
    {
        irq_cb();
    }
}

void EventKernel::DrainPosted()
{
    while (m_posted_len > 0U)
    {
        const CallbackFn fn = m_posted[0];
        --m_posted_len;
        std::move(m_posted.begin() + 1,
                  m_posted.begin() + static_cast<std::ptrdiff_t>(m_posted_len + 1U),
                  m_posted.begin());
        if (fn != nullptr)
        {
            fn();
        }
    }
}

void EventKernel::ServicePending()
{
    if (m_in_interrupt || m_in_critical_section)
    {
        return;
    }
    m_in_interrupt = true;
    for (;;)
    {
        const unsigned ready = m_irq_latched & m_irq_mask;
        if (ready != 0U)
        {
            int line = 0;
            while ((ready & (1U << static_cast<unsigned>(line))) == 0U)
            {
                ++line;
            }
            ServiceLine(line);
        }
        else if (m_pending_len > 0U)
        {
            const PendingEvent ev = m_pending[0];
            --m_pending_len;
            std::move(m_pending.begin() + 1,
                      m_pending.begin() + static_cast<std::ptrdiff_t>(m_pending_len + 1U),
                      m_pending.begin());
            DeliverNow(ev.desc, ev.spec);
        }
        else if (m_posted_len > 0U)
        {
            DrainPosted();
        }
        else
        {
            break;
        }
    }
    m_in_interrupt = false;
}

std::uint32_t EventKernel::CounterClock(std::size_t index, std::int32_t mode) const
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
        const bool pal = (m_video_mode != nullptr && m_video_mode() == kModePal);
        return pal ? kHBlankPalHz : kHBlankNtscHz;
    }
    return kSystemClockHz / kSystemClockDiv8;
}

void EventKernel::ServiceSingleTimer(std::size_t idx, std::uint32_t now)
{
    RootCounter& c = m_counters[idx];
    if (c.period_us == 0U || !c.irq)
    {
        return;
    }
    const int line = kIrqRCnt0 + static_cast<int>(idx);
    const unsigned bit = 1U << static_cast<unsigned>(line);
    if (static_cast<std::int32_t>(now - c.next_us) > kMaxCatchupUs)
    {
        c.last_us = now;
        c.next_us = now + c.period_us;
        c.frac_acc = 0;
    }
    while (IsDue(c.next_us, now))
    {
        c.last_us = c.next_us;
        c.next_us += c.period_us;
        c.frac_acc += c.period_frac;
        if (c.frac_acc >= c.clock_hz)
        {
            c.frac_acc -= c.clock_hz;
            ++c.next_us;
        }
        if ((m_irq_mask & bit) != 0U)
        {
            ServiceLine(line);
        }
        else
        {
            m_irq_latched |= bit;
        }
    }
}

void EventKernel::ServiceTimers()
{
    if (!m_any_timer_active || m_in_interrupt || m_in_critical_section)
    {
        return;
    }
    const std::uint32_t now = NowUs();
    m_in_interrupt = true;
    for (std::size_t i = 0; i < kCounterCount; ++i)
    {
        ServiceSingleTimer(i, now);
    }
    m_in_interrupt = false;
    ServicePending();
}

void EventKernel::DmaComplete(int channel)
{
    if (channel < 0 || std::cmp_greater_equal(channel, kDmaChCount))
    {
        return;
    }
    if (m_dma_callbacks[static_cast<std::size_t>(channel)] != nullptr)
    {
        m_dma_pending |= 1U << static_cast<unsigned>(channel);
        m_irq_latched |= 1U << kIrqDma;
        ServicePending();
    }
}

void* EventKernel::DmaCallback(int channel, CallbackFn callback)
{
    if (channel < 0 || std::cmp_greater_equal(channel, kDmaChCount))
    {
        return nullptr;
    }
    const auto idx = static_cast<std::size_t>(channel);
    const CallbackFn prev = m_dma_callbacks[idx];
    m_dma_callbacks[idx] = callback;
    if (callback == nullptr)
    {
        m_dma_pending &= ~(1U << static_cast<unsigned>(channel));
        if (m_dma_pending == 0U)
        {
            m_irq_latched &= ~(1U << kIrqDma);
        }
    }
    const bool any_dma =
        std::ranges::any_of(m_dma_callbacks, [](CallbackFn fn) { return fn != nullptr; });
    unsigned& mask = m_callbacks_running ? m_irq_mask : m_irq_saved_mask;
    if (any_dma || m_irq_callbacks[kIrqDma] != nullptr)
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

void EventKernel::Raise(std::uint32_t desc, std::uint32_t spec)
{
    if (m_pending_len < kPendingCap)
    {
        m_pending[m_pending_len++] = PendingEvent{.desc = desc, .spec = spec};
    }
    ServicePending();
}

void EventKernel::Post(CallbackFn fn)
{
    if (m_posted_len < kPostedCap)
    {
        m_posted[m_posted_len++] = fn;
    }
    ServicePending();
}

void EventKernel::Poll()
{
    ServiceTimers();
}

void EventKernel::VBlank()
{
    ServiceTimers();
    m_irq_latched |= 1U << kIrqVBlank;
    ServicePending();
}

void EventKernel::ExitCriticalSection()
{
    if (!m_in_critical_section)
    {
        return;
    }
    m_in_critical_section = false;
    ServicePending();
}

std::int32_t EventKernel::OpenEvent(std::uint32_t desc, std::uint32_t spec, std::int32_t mode,
                                    EventHandlerFn func)
{
    for (std::size_t i = 0; i < kEventCount; ++i)
    {
        EventSlot& ev = m_events[i];
        if (ev.status == kEvStUnused)
        {
            ev.desc = desc;
            ev.spec = spec;
            ev.mode = mode;
            ev.handler = func;
            ev.status = kEvStWait;
            return static_cast<std::int32_t>(kDescEv | static_cast<std::uint32_t>(i));
        }
    }
    return -1;
}

std::int32_t EventKernel::CloseEvent(std::int32_t event)
{
    EventSlot* ev = EventAt(event);
    if (ev == nullptr)
    {
        return 0;
    }
    ev->status = kEvStUnused;
    return 1;
}

std::int32_t EventKernel::EnableEvent(std::int32_t event)
{
    return SetEventStatus(event, kEvStActive);
}

std::int32_t EventKernel::DisableEvent(std::int32_t event)
{
    return SetEventStatus(event, kEvStWait);
}

std::int32_t EventKernel::TestEvent(std::int32_t event)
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

std::int32_t EventKernel::WaitEvent(std::int32_t event)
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
    const bool was_crit = m_in_critical_section;
    if (was_crit)
    {
        ExitCriticalSection();
    }
    ServiceTimers();
    const std::int32_t ret = (ev->status == kEvStAlready) ? (ev->status = kEvStActive, 1) : 0;
    if (was_crit)
    {
        EnterCriticalSection();
    }
    return ret;
}

void EventKernel::DeliverEvent(std::uint32_t ev1, std::uint32_t ev2)
{
    DeliverNow(ev1, ev2);
}

void EventKernel::UnDeliverEvent(std::uint32_t ev1, std::uint32_t ev2)
{
    for (EventSlot& ev : m_events)
    {
        if (ev.desc == ev1 && ev.spec == ev2 && ev.mode == kEvMdNoIntr && ev.status == kEvStAlready)
        {
            ev.status = kEvStActive;
        }
    }
}

std::int32_t EventKernel::SetRCnt(std::int32_t spec, std::uint16_t target, std::int32_t mode)
{
    const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & kEventSlotMask);
    if (idx >= kCounterCount)
    {
        return 0;
    }
    RootCounter& c = m_counters[idx];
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
    const std::uint32_t now_us = NowUs();
    c.last_us = now_us;
    c.next_us = now_us + c.period_us;
    c.frac_acc = 0;
    m_any_timer_active = true;
    return 1;
}

std::int32_t EventKernel::GetRCnt(std::int32_t spec) const
{
    const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & kEventSlotMask);
    if (idx >= kCounterCount)
    {
        return 0;
    }
    const RootCounter& c = m_counters[idx];
    if (c.period_us == 0U)
    {
        return 0;
    }
    const std::uint32_t phase = (NowUs() - c.last_us) % c.period_us;
    const std::uint32_t ticks = (phase * c.ticks_per_us_q15) >> kQ15Shift;
    return static_cast<std::int32_t>(std::min(ticks, c.target - 1U));
}

std::int32_t EventKernel::ResetRCnt(std::int32_t spec)
{
    const auto idx = static_cast<std::size_t>(static_cast<unsigned>(spec) & kEventSlotMask);
    if (idx >= kCounterCount)
    {
        return 0;
    }
    RootCounter& c = m_counters[idx];
    const std::uint32_t now_us = NowUs();
    c.last_us = now_us;
    c.next_us = now_us + c.period_us;
    c.frac_acc = 0;
    return 1;
}

std::int32_t EventKernel::StartRCnt(std::int32_t spec)
{
    const int line = CounterLine(spec);
    if (line < 0)
    {
        return 0;
    }
    m_irq_mask |= 1U << static_cast<unsigned>(line);
    ServicePending();
    return line != kIrqVBlank ? 1 : 0;
}

std::int32_t EventKernel::StopRCnt(std::int32_t spec)
{
    const int line = CounterLine(spec);
    if (line < 0)
    {
        return 0;
    }
    m_irq_mask &= ~(1U << static_cast<unsigned>(line));
    return 1;
}

std::int32_t EventKernel::ChangeClearRCnt(std::int32_t t, std::int32_t flag)
{
    if (t < 0 || std::cmp_greater_equal(t, kAutoAckCount))
    {
        return 0;
    }
    const auto idx = static_cast<std::size_t>(t);
    const std::int32_t prev = m_rcnt_auto_ack[idx];
    m_rcnt_auto_ack[idx] = flag;
    return prev;
}

std::intptr_t EventKernel::VSyncCallbacks(int ch, CallbackFn f)
{
    if (ch < 0 || std::cmp_greater_equal(ch, kVSyncChCount))
    {
        return 0;
    }
    const auto idx = static_cast<std::size_t>(ch);
    const CallbackFn prev = m_vsync_callbacks[idx];
    m_vsync_callbacks[idx] = f;
    return reinterpret_cast<std::intptr_t>(prev);
}

std::intptr_t EventKernel::VSyncCallback(CallbackFn f)
{
    return VSyncCallbacks(kVSyncDefaultCh, f);
}

void* EventKernel::InterruptCallback(int irq, CallbackFn cb)
{
    if (irq < 0 || irq >= kIrqCount)
    {
        return nullptr;
    }
    const auto idx = static_cast<std::size_t>(irq);
    const CallbackFn prev = m_irq_callbacks[idx];
    m_irq_callbacks[idx] = cb;
    if (irq == kIrqVBlank)
    {
        m_default_vsync_dispatch = false;
    }
    if (cb != nullptr)
    {
        m_irq_mask |= 1U << static_cast<unsigned>(irq);
    }
    else
    {
        m_irq_mask &= ~(1U << static_cast<unsigned>(irq));
    }
    ServicePending();
    return reinterpret_cast<void*>(prev);
}

int EventKernel::SetIntrMask(int mask)
{
    const int prev = static_cast<int>(m_irq_mask);
    m_irq_mask = static_cast<unsigned>(mask) & kIrqAll;
    ServicePending();
    return prev;
}

int EventKernel::ResetCallback()
{
    if (m_callbacks_running)
    {
        return 0;
    }
    m_irq_callbacks.fill(nullptr);
    m_vsync_callbacks.fill(nullptr);
    m_dma_callbacks.fill(nullptr);
    m_dma_pending = 0;
    m_default_vsync_dispatch = true;
    m_irq_mask = 1U << kIrqVBlank;
    m_irq_latched = 0;
    m_callbacks_running = true;
    return 1;
}

int EventKernel::StopCallback()
{
    if (!m_callbacks_running)
    {
        return 0;
    }
    m_irq_saved_mask = m_irq_mask;
    m_irq_mask = 0;
    m_irq_latched = 0;
    m_dma_pending = 0;
    m_callbacks_running = false;
    return 1;
}

int EventKernel::RestartCallback()
{
    if (m_callbacks_running)
    {
        return 0;
    }
    m_irq_mask = m_irq_saved_mask;
    m_callbacks_running = true;
    ServicePending();
    return 1;
}

struct EventSlotSnapshotPod
{
    std::int32_t status = 0;
    std::uint32_t desc = 0;
    std::uint32_t spec = 0;
    std::int32_t mode = 0;
    std::uint32_t handler_guest = 0;
};

struct RootCounterSnapshotPod
{
    std::uint32_t last_us = 0;
    std::uint32_t next_us = 0;
    std::uint32_t period_us = 0;
    std::uint32_t period_frac = 0;
    std::uint32_t frac_acc = 0;
    std::uint32_t clock_hz = 0;
    std::uint32_t ticks_per_us_q15 = 0;
    std::uint32_t target = 0;
    std::uint32_t irq = 0;
};

struct PendingEventSnapshotPod
{
    std::uint32_t desc = 0;
    std::uint32_t spec = 0;
};

struct EventKernelSnapshotPod
{
    std::uint64_t count = 0;
    std::int32_t pending_vblanks = 0;
    std::int32_t hblank_queries = 0;
    std::int32_t last_yield_mode = 0;
    std::uint32_t pending_len = 0;
    std::uint32_t irq_mask = 1U;
    std::uint32_t irq_latched = 0;
    std::uint32_t irq_saved_mask = 0;
    std::uint32_t dma_pending = 0;
    std::uint32_t flags = 0;
    std::array<std::int32_t, EventKernel::kAutoAckCount> rcnt_auto_ack{};
    std::array<EventSlotSnapshotPod, EventKernel::kEventCount> events{};
    std::array<RootCounterSnapshotPod, EventKernel::kCounterCount> counters{};
    std::array<PendingEventSnapshotPod, EventKernel::kPendingCap> pending{};
    std::array<std::uint32_t, EventKernel::kVSyncChCount> vsync_callbacks{};
    std::array<std::uint32_t, EventKernel::kIrqCount> irq_callbacks{};
    std::array<std::uint32_t, EventKernel::kDmaChCount> dma_callbacks{};
};

constexpr std::uint32_t kEventFlagDefaultVSync = 1U << 0U;
constexpr std::uint32_t kEventFlagCallbacksRunning = 1U << 1U;
constexpr std::uint32_t kEventFlagInCritical = 1U << 2U;
constexpr std::uint32_t kEventFlagInInterrupt = 1U << 3U;
constexpr std::uint32_t kEventFlagAnyTimerActive = 1U << 4U;

std::size_t EventKernel::VSyncSnapshotSize() noexcept
{
    return sizeof(EventKernelSnapshotPod);
}

bool EventKernel::ValidateVSyncSnapshot(std::span<const std::uint8_t> data) noexcept
{
    if (data.size() != sizeof(EventKernelSnapshotPod))
    {
        return false;
    }
    EventKernelSnapshotPod pod{};
    std::memcpy(&pod, data.data(), sizeof(pod));
    return pod.pending_len <= kPendingCap;
}

bool EventKernel::CaptureVSyncSnapshot(std::vector<std::uint8_t>& out) const
{
    EventKernelSnapshotPod pod{};
    pod.count = m_vsync_count;
    pod.pending_vblanks = static_cast<std::int32_t>(m_pending_vblanks);
    pod.hblank_queries = static_cast<std::int32_t>(m_hblank_queries);
    pod.last_yield_mode = static_cast<std::int32_t>(m_last_yield_mode);
    pod.pending_len = static_cast<std::uint32_t>(m_pending_len);
    pod.irq_mask = m_irq_mask;
    pod.irq_latched = m_irq_latched;
    pod.irq_saved_mask = m_irq_saved_mask;
    pod.dma_pending = m_dma_pending;
    pod.flags = (m_default_vsync_dispatch ? kEventFlagDefaultVSync : 0U) |
                (m_callbacks_running ? kEventFlagCallbacksRunning : 0U) |
                (m_in_critical_section ? kEventFlagInCritical : 0U) |
                (m_in_interrupt ? kEventFlagInInterrupt : 0U) |
                (m_any_timer_active ? kEventFlagAnyTimerActive : 0U);
    for (std::size_t i = 0; i < kAutoAckCount; ++i)
    {
        pod.rcnt_auto_ack[i] = static_cast<std::int32_t>(m_rcnt_auto_ack[i]);
    }
    for (std::size_t i = 0; i < kEventCount; ++i)
    {
        pod.events[i] = {static_cast<std::int32_t>(m_events[i].status), m_events[i].desc,
                         m_events[i].spec, static_cast<std::int32_t>(m_events[i].mode),
                         PackableGuestAddress(reinterpret_cast<const void*>(
                             reinterpret_cast<std::uintptr_t>(m_events[i].handler)))};
    }
    for (std::size_t i = 0; i < kCounterCount; ++i)
    {
        const RootCounter& c = m_counters[i];
        pod.counters[i] = {c.last_us,  c.next_us,          c.period_us, c.period_frac,  c.frac_acc,
                           c.clock_hz, c.ticks_per_us_q15, c.target,    c.irq ? 1U : 0U};
    }
    for (std::size_t i = 0; i < kPendingCap; ++i)
    {
        pod.pending[i] = {m_pending[i].desc, m_pending[i].spec};
    }
    for (std::size_t i = 0; i < kVSyncChCount; ++i)
    {
        pod.vsync_callbacks[i] = PackableGuestAddress(
            reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(m_vsync_callbacks[i])));
    }
    for (std::size_t i = 0; i < kIrqCount; ++i)
    {
        pod.irq_callbacks[i] = PackableGuestAddress(
            reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(m_irq_callbacks[i])));
    }
    for (std::size_t i = 0; i < kDmaChCount; ++i)
    {
        pod.dma_callbacks[i] = PackableGuestAddress(
            reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(m_dma_callbacks[i])));
    }
    out.resize(sizeof(pod));
    std::memcpy(out.data(), &pod, sizeof(pod));
    return true;
}

bool EventKernel::RestoreVSyncSnapshot(std::span<const std::uint8_t> data)
{
    if (!ValidateVSyncSnapshot(data))
    {
        return false;
    }
    EventKernelSnapshotPod pod{};
    std::memcpy(&pod, data.data(), sizeof(pod));
    m_vsync_count = pod.count;
    m_pending_vblanks = static_cast<int>(pod.pending_vblanks);
    m_hblank_queries = static_cast<int>(pod.hblank_queries);
    m_last_yield_mode = static_cast<int>(pod.last_yield_mode);
    m_pending_len = pod.pending_len;
    m_irq_mask = pod.irq_mask;
    m_irq_latched = pod.irq_latched;
    m_irq_saved_mask = pod.irq_saved_mask;
    m_dma_pending = pod.dma_pending;
    m_default_vsync_dispatch = (pod.flags & kEventFlagDefaultVSync) != 0U;
    m_callbacks_running = (pod.flags & kEventFlagCallbacksRunning) != 0U;
    m_in_critical_section = (pod.flags & kEventFlagInCritical) != 0U;
    m_in_interrupt = (pod.flags & kEventFlagInInterrupt) != 0U;
    m_any_timer_active = (pod.flags & kEventFlagAnyTimerActive) != 0U;
    for (std::size_t i = 0; i < kAutoAckCount; ++i)
    {
        m_rcnt_auto_ack[i] = pod.rcnt_auto_ack[i];
    }
    for (std::size_t i = 0; i < kEventCount; ++i)
    {
        m_events[i].status = pod.events[i].status;
        m_events[i].desc = pod.events[i].desc;
        m_events[i].spec = pod.events[i].spec;
        m_events[i].mode = pod.events[i].mode;
        m_events[i].handler =
            pod.events[i].handler_guest != 0U
                ? reinterpret_cast<EventHandlerFn>(
                      reinterpret_cast<std::uintptr_t>(HostPointer(pod.events[i].handler_guest)))
                : nullptr;
    }
    for (std::size_t i = 0; i < kCounterCount; ++i)
    {
        const RootCounterSnapshotPod& s = pod.counters[i];
        m_counters[i] = {s.last_us,  s.next_us,          s.period_us, s.period_frac, s.frac_acc,
                         s.clock_hz, s.ticks_per_us_q15, s.target,    s.irq != 0U};
    }
    for (std::size_t i = 0; i < kPendingCap; ++i)
    {
        m_pending[i] = {pod.pending[i].desc, pod.pending[i].spec};
    }
    for (std::size_t i = 0; i < kVSyncChCount; ++i)
    {
        m_vsync_callbacks[i] = pod.vsync_callbacks[i] != 0U
                                   ? reinterpret_cast<CallbackFn>(reinterpret_cast<std::uintptr_t>(
                                         HostPointer(pod.vsync_callbacks[i])))
                                   : nullptr;
    }
    for (std::size_t i = 0; i < kIrqCount; ++i)
    {
        m_irq_callbacks[i] = pod.irq_callbacks[i] != 0U
                                 ? reinterpret_cast<CallbackFn>(reinterpret_cast<std::uintptr_t>(
                                       HostPointer(pod.irq_callbacks[i])))
                                 : nullptr;
    }
    for (std::size_t i = 0; i < kDmaChCount; ++i)
    {
        m_dma_callbacks[i] = pod.dma_callbacks[i] != 0U
                                 ? reinterpret_cast<CallbackFn>(reinterpret_cast<std::uintptr_t>(
                                       HostPointer(pod.dma_callbacks[i])))
                                 : nullptr;
    }
    m_posted_len = 0U;
    return true;
}

Console::Console()
{
    cd.SetXaDecoder(&xa);
}

void Console::Init()
{
    spu.Init();
    xa.Reset();
    cd.SetXaDecoder(&xa);
    cd.Reset();
    events.Reset();
    memcards.Reset();
    arenas.Reset();
}

void Console::SoftReset()
{
    spu.Reset(true);
    xa.Reset();
    cd.Reset();
    events.ResetVSyncState();
    memcards.Reset();
    arenas.Reset();
}

void Console::Shutdown()
{
    xa.Reset();
    cd.Reset();
    events.Reset();
}

bool Console::CaptureSpuSnapshot(std::vector<std::uint8_t>& out) const
{
    out.clear();
    out.resize(Spu::SnapshotSize());
    if (!spu.CaptureSnapshot(out.data(), out.size()))
    {
        out.clear();
        return false;
    }
    return true;
}

bool Console::RestoreSpuSnapshot(std::span<const std::uint8_t> in)
{
    return spu.RestoreSnapshot(in.data(), in.size());
}

bool Console::CaptureCdSnapshot(std::vector<std::uint8_t>& out) const
{
    return cd.CaptureSnapshot(out);
}

bool Console::RestoreCdSnapshot(std::span<const std::uint8_t> in)
{
    return cd.RestoreSnapshot(in);
}

bool Console::CaptureVSyncSnapshot(std::vector<std::uint8_t>& out) const
{
    return events.CaptureVSyncSnapshot(out);
}

bool Console::RestoreVSyncSnapshot(std::span<const std::uint8_t> in)
{
    return events.RestoreVSyncSnapshot(in);
}

bool Console::CaptureMemCardSnapshot(std::vector<std::uint8_t>& out)
{
    return memcards.CaptureSnapshot(out);
}

bool Console::RestoreMemCardSnapshot(std::span<const std::uint8_t> in)
{
    return memcards.RestoreSnapshot(in);
}

bool Console::CaptureArenasSnapshot(std::vector<std::uint8_t>& out) const
{
    return arenas.CaptureSnapshot(out);
}

bool Console::RestoreArenasSnapshot(std::span<const std::uint8_t> in)
{
    return arenas.RestoreSnapshot(in);
}

Console* ActiveConsole()
{
    if (s_active_console == nullptr)
    {
        s_active_console = &DefaultConsole();
        SetActiveArenas(&s_active_console->arenas);
    }
    return s_active_console;
}

Console* SetActiveConsole(Console* console) noexcept
{
    Console* prev = s_active_console;
    s_active_console = console;
    SetActiveArenas(console != nullptr ? &console->arenas : nullptr);
    return prev;
}

}
