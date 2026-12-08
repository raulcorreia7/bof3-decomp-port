#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <utility>

namespace core
{

inline constexpr std::size_t kCacheLineBytes = 64U;

template <typename T, std::size_t Capacity> class SpscRing
{
    static_assert(Capacity >= 2U && (Capacity & (Capacity - 1U)) == 0U);

public:
    static constexpr std::size_t kMask = Capacity - 1U;

    SpscRing() = default;
    SpscRing(const SpscRing&) = delete;
    SpscRing& operator=(const SpscRing&) = delete;
    SpscRing(SpscRing&&) = delete;
    SpscRing& operator=(SpscRing&&) = delete;
    ~SpscRing() = default;

    [[nodiscard]] bool TryPush(const T& item) noexcept
    {
        const std::size_t write = m_write.load(std::memory_order_relaxed);
        const std::size_t next = (write + 1U) & kMask;
        if (next == m_read.load(std::memory_order_acquire))
        {
            return false;
        }
        m_slots[write] = item;
        m_write.store(next, std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool TryPush(T&& item) noexcept
    {
        const std::size_t write = m_write.load(std::memory_order_relaxed);
        const std::size_t next = (write + 1U) & kMask;
        if (next == m_read.load(std::memory_order_acquire))
        {
            return false;
        }
        m_slots[write] = std::move(item);
        m_write.store(next, std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool TryPop(T& out) noexcept
    {
        const std::size_t read = m_read.load(std::memory_order_relaxed);
        if (read == m_write.load(std::memory_order_acquire))
        {
            return false;
        }
        out = std::move(m_slots[read]);
        m_read.store((read + 1U) & kMask, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::size_t Size() const noexcept
    {
        const std::size_t write = m_write.load(std::memory_order_acquire);
        const std::size_t read = m_read.load(std::memory_order_acquire);
        return (write - read) & kMask;
    }

    [[nodiscard]] bool Empty() const noexcept
    {
        return m_write.load(std::memory_order_acquire) == m_read.load(std::memory_order_acquire);
    }

    [[nodiscard]] static constexpr std::size_t UsableCapacity() noexcept { return Capacity - 1U; }

    void Clear() noexcept
    {
        m_write.store(0U, std::memory_order_relaxed);
        m_read.store(0U, std::memory_order_relaxed);
    }

private:
    alignas(kCacheLineBytes) std::atomic<std::size_t> m_write{0U};
    alignas(kCacheLineBytes) std::atomic<std::size_t> m_read{0U};
    alignas(kCacheLineBytes) std::array<T, Capacity> m_slots{};
};

}
