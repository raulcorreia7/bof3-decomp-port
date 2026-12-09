#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace core
{

template <typename T> class TripleBuffer
{
public:
    TripleBuffer() = default;
    TripleBuffer(const TripleBuffer&) = delete;
    TripleBuffer& operator=(const TripleBuffer&) = delete;
    TripleBuffer(TripleBuffer&&) = delete;
    TripleBuffer& operator=(TripleBuffer&&) = delete;
    ~TripleBuffer() = default;

    [[nodiscard]] T& WriteBuffer() noexcept { return m_slots[m_back]; }

    void Publish() noexcept
    {
        const auto next_mid = static_cast<std::uint8_t>(m_back | kDirtyBit);
        const std::uint8_t prev = m_middle.exchange(next_mid, std::memory_order_acq_rel);
        m_back = static_cast<std::uint8_t>(prev & kIndexMask);
    }

    [[nodiscard]] bool AcquireLatest() noexcept
    {
        if ((m_middle.load(std::memory_order_acquire) & kDirtyBit) == 0U)
        {
            return false;
        }
        const std::uint8_t prev = m_middle.exchange(m_front, std::memory_order_acq_rel);
        m_front = static_cast<std::uint8_t>(prev & kIndexMask);
        return true;
    }

    [[nodiscard]] const T& ReadBuffer() const noexcept { return m_slots[m_front]; }

    [[nodiscard]] bool HasNewData() const noexcept
    {
        return (m_middle.load(std::memory_order_acquire) & kDirtyBit) != 0U;
    }

private:
    static constexpr std::size_t kCacheLineBytes = 64U;
    static constexpr std::size_t kSlotCount = 3U;
    static constexpr std::uint8_t kDirtyBit = 0x80U;
    static constexpr std::uint8_t kIndexMask = 0x03U;

    alignas(kCacheLineBytes) std::array<T, kSlotCount> m_slots{};
    alignas(kCacheLineBytes) std::uint8_t m_back = 0U;
    alignas(kCacheLineBytes) std::atomic<std::uint8_t> m_middle{1U};
    alignas(kCacheLineBytes) std::uint8_t m_front = 2U;
};

}
