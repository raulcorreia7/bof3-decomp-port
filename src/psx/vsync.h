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
    static constexpr std::size_t kDmaChCount = 7U;
    static constexpr std::size_t kPendingCap = 32U;
    static constexpr int kIrqCount = 11;
    static constexpr std::size_t kPadPortCount = 2U;

    using EventHandlerFn = std::int32_t (*)();
    using CallbackFn = void (*)();
    using VideoModeFn = std::int32_t (*)();

    EventKernel() = default;

    void SetVideoModeSource(VideoModeFn video_mode) noexcept { m_video_mode = video_mode; }

    void Reset();
    void ResetVSyncState();

    [[nodiscard]] std::uint64_t VSyncCount() const noexcept { return m_vsync_count; }

    [[nodiscard]] int PendingVBlanks() const noexcept { return m_pending_vblanks; }

    [[nodiscard]] int LastYieldMode() const noexcept { return m_last_yield_mode; }

    void SetPendingVBlanks(int pending) noexcept { m_pending_vblanks = pending; }

    void SetLastYieldMode(int mode) noexcept { m_last_yield_mode = mode; }

    void ConsumeOneVBlank() noexcept;
    void NoteGpuCycles(std::uint32_t cycles) noexcept;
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
    void Poll();
    void VBlank();

    void EnterCriticalSection() noexcept { m_in_critical_section = true; }

    void ExitCriticalSection();

    std::int32_t OpenEvent(std::uint32_t desc, std::uint32_t spec, std::int32_t mode,
                           EventHandlerFn func);
    std::int32_t CloseEvent(std::int32_t event);
    std::int32_t EnableEvent(std::int32_t event);
    std::int32_t DisableEvent(std::int32_t event);
    std::int32_t TestEvent(std::int32_t event);
    std::int32_t WaitEvent(std::int32_t event);
    void DeliverEvent(std::uint32_t ev1, std::uint32_t ev2);

    std::int32_t SetRCnt(std::int32_t spec, std::uint16_t target, std::int32_t mode);
    std::int32_t ResetRCnt(std::int32_t spec);

    std::intptr_t VSyncCallback(CallbackFn f);
    void* InterruptCallback(int irq, CallbackFn cb);

    int ResetCallback();
    int StopCallback();
    int RestartCallback();

    [[nodiscard]] std::uint32_t RandSeed() const noexcept { return m_rand_seed; }

    void SetRandSeed(std::uint32_t seed) noexcept { m_rand_seed = seed; }

    int NextRand() noexcept;

    [[nodiscard]] int CheckCallback() const noexcept { return m_in_interrupt ? 1 : 0; }

    [[nodiscard]] bool IsPal() const noexcept;

    [[nodiscard]] static bool ValidateVSyncSnapshot(std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] bool CaptureVSyncSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreVSyncSnapshot(std::span<const std::uint8_t> data);

private:
    struct EventSlot
    {
        std::int32_t status = 0;
        std::uint32_t desc = 0;
        std::uint32_t spec = 0;
        std::int32_t mode = 0;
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
    [[nodiscard]] std::uint32_t CounterClock(std::size_t index, std::int32_t mode) const;
    EventSlot* EventAt(std::int32_t event);
    std::int32_t SetEventStatus(std::int32_t event, std::int32_t status);
    void DeliverNow(std::uint32_t desc, std::uint32_t spec);
    void DispatchDmaCallbacks();
    void ServiceLine(int line);
    void ServicePending();
    void ServiceSingleTimer(std::size_t idx, std::uint32_t now);
    void ServiceTimers();

    std::array<EventSlot, kEventCount> m_events{};
    std::array<RootCounter, kCounterCount> m_counters{};
    std::array<PendingEvent, kPendingCap> m_pending{};
    std::size_t m_pending_len = 0;
    CallbackFn m_vsync_callback = nullptr;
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
    std::uint64_t m_gpu_cycles_in_vblank = 0;
    int m_pending_vblanks = 0;
    int m_hblank_queries = 0;
    int m_last_yield_mode = 0;
    std::array<char*, kPadPortCount> m_pad_buffers{};
    std::array<int, kPadPortCount> m_pad_lens{};
    std::uint32_t m_rand_seed = 0U;

    VideoModeFn m_video_mode = nullptr;
};

void ResetVSyncState();

[[nodiscard]] std::uint64_t VSyncCount();

[[nodiscard]] int PendingVBlanks();

[[nodiscard]] int LastYieldMode();

void ConsumeOneVBlank();
void NoteGpuCycles(std::uint32_t cycles) noexcept;

[[nodiscard]] int SyntheticHBlank();

void RefreshPadBuffers();

void RunKernelVBlank();

inline constexpr std::size_t kPadBufferSize = 34;

[[nodiscard]] bool IsPalVideoMode();
void SetPadBuffer(int port, std::span<const char> buffer);

[[nodiscard]] bool ValidateVSyncSnapshot(std::span<const std::uint8_t> data) noexcept;

[[nodiscard]] bool CaptureVSyncSnapshot(std::vector<std::uint8_t>& out);

[[nodiscard]] bool RestoreVSyncSnapshot(std::span<const std::uint8_t> data);

} // namespace psx
