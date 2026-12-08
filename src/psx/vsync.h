#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace psx
{

class EventKernel
{
public:
    static constexpr std::size_t kEventCount = 16U;
    static constexpr std::size_t kCounterCount = 3U;
    static constexpr std::size_t kAutoAckCount = 4U;
    static constexpr std::size_t kVSyncChCount = 8U;
    static constexpr std::size_t kDmaChCount = 7U;
    static constexpr std::size_t kPendingCap = 32U;
    static constexpr std::size_t kPostedCap = 16U;
    static constexpr int kIrqCount = 11;
    static constexpr std::size_t kPadPortCount = 2U;

    using EventHandlerFn = long (*)();
    using CallbackFn = void (*)();
    using ClockUsFn = std::uint32_t (*)();
    using VideoModeFn = long (*)();

    EventKernel() = default;

    void SetClockSource(ClockUsFn clock_us) noexcept { m_clock_us = clock_us; }

    void SetVideoModeSource(VideoModeFn video_mode) noexcept { m_video_mode = video_mode; }

    void Reset();
    void ResetVSyncState();

    [[nodiscard]] std::uint64_t VSyncCount() const noexcept { return m_vsync_count; }

    [[nodiscard]] int PendingVBlanks() const noexcept { return m_pending_vblanks; }

    [[nodiscard]] int LastYieldMode() const noexcept { return m_last_yield_mode; }

    void SetPendingVBlanks(int pending) noexcept { m_pending_vblanks = pending; }

    void SetLastYieldMode(int mode) noexcept { m_last_yield_mode = mode; }

    void ConsumeOneVBlank() noexcept;
    [[nodiscard]] int SyntheticHBlank() noexcept;

    void SetPadBuffers(char* buf_a, int len_a, char* buf_b, int len_b) noexcept;

    [[nodiscard]] char* PadBuffer(std::size_t port) const noexcept
    {
        return port < kPadPortCount ? m_pad_buffers[port] : nullptr;
    }

    [[nodiscard]] int PadBufferLen(std::size_t port) const noexcept
    {
        return port < kPadPortCount ? m_pad_lens[port] : 0;
    }

    void DmaComplete(int channel);
    void* DmaCallback(int channel, CallbackFn callback);
    void Raise(std::uint32_t desc, std::uint32_t spec);
    void Post(CallbackFn fn);
    void Poll();
    void VBlank();

    void EnterCriticalSection() noexcept { m_in_critical_section = true; }

    void ExitCriticalSection();

    long OpenEvent(std::uint32_t desc, std::uint32_t spec, long mode, EventHandlerFn func);
    long CloseEvent(long event);
    long EnableEvent(long event);
    long DisableEvent(long event);
    long TestEvent(long event);
    long WaitEvent(long event);
    void DeliverEvent(std::uint32_t ev1, std::uint32_t ev2);
    void UnDeliverEvent(std::uint32_t ev1, std::uint32_t ev2);

    long SetRCnt(long spec, std::uint16_t target, long mode);
    long GetRCnt(long spec) const;
    long ResetRCnt(long spec);
    long StartRCnt(long spec);
    long StopRCnt(long spec);
    long ChangeClearRCnt(long t, long flag);

    std::intptr_t VSyncCallbacks(int ch, CallbackFn f);
    std::intptr_t VSyncCallback(CallbackFn f);
    void* InterruptCallback(int irq, CallbackFn cb);
    int SetIntrMask(int mask);

    [[nodiscard]] int GetIntrMask() const noexcept { return static_cast<int>(m_irq_mask); }

    int ResetCallback();
    int StopCallback();
    int RestartCallback();

    [[nodiscard]] int CheckCallback() const noexcept { return m_in_interrupt ? 1 : 0; }

    [[nodiscard]] static std::size_t VSyncSnapshotSize() noexcept;
    [[nodiscard]] static bool ValidateVSyncSnapshot(std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] bool CaptureVSyncSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreVSyncSnapshot(std::span<const std::uint8_t> data);

private:
    struct EventSlot
    {
        long status = 0;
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

    [[nodiscard]] std::uint32_t NowUs() const;
    [[nodiscard]] std::uint32_t CounterClock(std::size_t index, long mode) const;
    EventSlot* EventAt(long event);
    long SetEventStatus(long event, long status);
    void DeliverNow(std::uint32_t desc, std::uint32_t spec);
    void DispatchVSyncCallbacks();
    void DispatchDmaCallbacks();
    void ServiceLine(int line);
    void DrainPosted();
    void ServicePending();
    void ServiceSingleTimer(std::size_t idx, std::uint32_t now);
    void ServiceTimers();

    std::array<EventSlot, kEventCount> m_events{};
    std::array<RootCounter, kCounterCount> m_counters{};
    std::array<long, kAutoAckCount> m_rcnt_auto_ack = {1, 1, 1, 1};
    std::array<PendingEvent, kPendingCap> m_pending{};
    std::size_t m_pending_len = 0;
    std::array<CallbackFn, kPostedCap> m_posted{};
    std::size_t m_posted_len = 0;
    std::array<CallbackFn, kVSyncChCount> m_vsync_callbacks{};
    std::array<CallbackFn, kIrqCount> m_irq_callbacks{};
    std::array<CallbackFn, kDmaChCount> m_dma_callbacks{};
    bool m_default_vsync_dispatch = true;
    unsigned m_irq_mask = 1U;
    unsigned m_irq_latched = 0;
    unsigned m_irq_saved_mask = 0;
    unsigned m_dma_pending = 0;
    bool m_callbacks_running = true;
    bool m_in_critical_section = false;
    bool m_in_interrupt = false;
    bool m_any_timer_active = false;

    std::uint64_t m_vsync_count = 0;
    int m_pending_vblanks = 0;
    int m_hblank_queries = 0;
    int m_last_yield_mode = 0;
    std::array<char*, kPadPortCount> m_pad_buffers{};
    std::array<int, kPadPortCount> m_pad_lens{};

    ClockUsFn m_clock_us = nullptr;
    VideoModeFn m_video_mode = nullptr;
};

void ResetVSyncState();

[[nodiscard]] std::uint64_t VSyncCount();

[[nodiscard]] int PendingVBlanks();

[[nodiscard]] int LastYieldMode();

void ConsumeOneVBlank();

[[nodiscard]] int SyntheticHBlank();

void RefreshPadBuffers();

void RunKernelVBlank();

[[nodiscard]] bool ValidateVSyncSnapshot(std::span<const std::uint8_t> data) noexcept;

[[nodiscard]] bool CaptureVSyncSnapshot(std::vector<std::uint8_t>& out);

[[nodiscard]] bool RestoreVSyncSnapshot(std::span<const std::uint8_t> data);

} // namespace psx
