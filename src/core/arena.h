#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace core
{

class Arena
{
public:
    Arena() noexcept = default;

    Arena(std::byte* storage, std::size_t capacity) noexcept
        : m_base(storage), m_capacity(capacity), m_offset(0U)
    {
    }

    explicit Arena(std::span<std::byte> storage) noexcept
        : m_base(storage.data()), m_capacity(storage.size()), m_offset(0U)
    {
    }

    [[nodiscard]] void* AllocBytes(std::size_t size,
                                   std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        if (m_base == nullptr || alignment == 0U || (alignment & (alignment - 1U)) != 0U)
        {
            return nullptr;
        }
        const auto base_addr = reinterpret_cast<std::uintptr_t>(m_base);
        const std::uintptr_t cur_addr = base_addr + m_offset;
        const std::uintptr_t mask = alignment - 1U;
        const std::uintptr_t aligned = (cur_addr + mask) & ~mask;
        const std::size_t aligned_offset = static_cast<std::size_t>(aligned - base_addr);
        if (aligned_offset > m_capacity || size > m_capacity - aligned_offset)
        {
            return nullptr;
        }
        m_offset = aligned_offset + size;
        return m_base + aligned_offset;
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] T* Alloc(std::size_t count = 1U) noexcept
    {
        if (count > (m_capacity / sizeof(T)))
        {
            return nullptr;
        }
        return static_cast<T*>(AllocBytes(count * sizeof(T), alignof(T)));
    }

    template <typename T>
        requires std::is_trivially_destructible_v<T>
    [[nodiscard]] std::span<T> AllocSpan(std::size_t count) noexcept
    {
        if (count == 0U)
        {
            return {};
        }
        T* ptr = Alloc<T>(count);
        return ptr != nullptr ? std::span<T>(ptr, count) : std::span<T>{};
    }

    [[nodiscard]] std::string_view DupString(std::string_view text) noexcept
    {
        char* dst = Alloc<char>(text.size() + 1U);
        if (dst == nullptr)
        {
            return {};
        }
        if (!text.empty())
        {
            std::memcpy(dst, text.data(), text.size());
        }
        dst[text.size()] = '\0';
        return {dst, text.size()};
    }

    [[nodiscard]] std::size_t Mark() const noexcept { return m_offset; }

    void Rewind(std::size_t mark) noexcept
    {
        if (mark <= m_offset)
        {
            m_offset = mark;
        }
    }

    void Reset() noexcept { m_offset = 0U; }

    [[nodiscard]] std::size_t Used() const noexcept { return m_offset; }

    [[nodiscard]] std::size_t Capacity() const noexcept { return m_capacity; }

    [[nodiscard]] std::size_t Remaining() const noexcept { return m_capacity - m_offset; }

private:
    std::byte* m_base = nullptr;
    std::size_t m_capacity = 0U;
    std::size_t m_offset = 0U;
};

class ArenaScope
{
public:
    explicit ArenaScope(Arena& arena) noexcept : m_arena(arena), m_mark(arena.Mark()) {}

    ~ArenaScope() noexcept { m_arena.Rewind(m_mark); }

    ArenaScope(const ArenaScope&) = delete;
    ArenaScope& operator=(const ArenaScope&) = delete;

private:
    Arena& m_arena;
    std::size_t m_mark;
};

template <std::size_t kBytes> class StackArena
{
public:
    StackArena() noexcept : m_arena(m_storage.data(), kBytes) {}

    StackArena(const StackArena&) = delete;
    StackArena& operator=(const StackArena&) = delete;

    [[nodiscard]] Arena& Get() noexcept { return m_arena; }

    [[nodiscard]] const Arena& Get() const noexcept { return m_arena; }

    void Reset() noexcept { m_arena.Reset(); }

private:
    alignas(std::max_align_t) std::array<std::byte, kBytes> m_storage{};
    Arena m_arena;
};

class HeapArena
{
public:
    explicit HeapArena(std::size_t capacity)
        : m_storage(capacity > 0U ? std::make_unique_for_overwrite<std::byte[]>(capacity)
                                  : nullptr),
          m_arena(m_storage.get(), capacity)
    {
    }

    HeapArena(const HeapArena&) = delete;
    HeapArena& operator=(const HeapArena&) = delete;
    HeapArena(HeapArena&&) noexcept = default;
    HeapArena& operator=(HeapArena&&) noexcept = default;

    [[nodiscard]] Arena& Get() noexcept { return m_arena; }

    [[nodiscard]] const Arena& Get() const noexcept { return m_arena; }

    void Reset() noexcept { m_arena.Reset(); }

private:
    std::unique_ptr<std::byte[]> m_storage;
    Arena m_arena;
};

inline constexpr std::size_t kSharedScratchArenaBytes = std::size_t{12U} * 1024U * 1024U;

class ScratchLease
{
public:
    ScratchLease() noexcept = default;

    ~ScratchLease() noexcept { Release(); }

    ScratchLease(const ScratchLease&) = delete;
    ScratchLease& operator=(const ScratchLease&) = delete;

    ScratchLease(ScratchLease&& other) noexcept : m_held(std::exchange(other.m_held, false)) {}

    ScratchLease& operator=(ScratchLease&& other) noexcept
    {
        if (this != &other)
        {
            Release();
            m_held = std::exchange(other.m_held, false);
        }
        return *this;
    }

    void Acquire() noexcept;
    void Release() noexcept;

    [[nodiscard]] bool Held() const noexcept { return m_held; }

private:
    bool m_held = false;
};

[[nodiscard]] Arena& SharedScratchArena() noexcept;
[[nodiscard]] std::size_t SharedScratchUserCount() noexcept;
[[nodiscard]] std::size_t SharedScratchCapacity() noexcept;

}
