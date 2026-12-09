#pragma once

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <type_traits>
#include <utility>

namespace core
{

template <typename T, typename Deleter> using UniqueHandle = std::unique_ptr<T, Deleter>;

struct FileCloser
{
    void operator()(std::FILE* file) const noexcept
    {
        if (file != nullptr)
        {
            (void)std::fclose(file);
        }
    }
};

using UniqueFile = UniqueHandle<std::FILE, FileCloser>;

struct MallocDeleter
{
    void operator()(void* ptr) const noexcept { std::free(ptr); }
};

template <typename T = void> using UniqueMalloc = UniqueHandle<T, MallocDeleter>;

template <typename T> [[nodiscard]] UniqueMalloc<T> MakeUniqueMalloc(std::size_t count) noexcept
{
    return UniqueMalloc<T>(static_cast<T*>(std::malloc(count * sizeof(T))));
}

template <typename T> [[nodiscard]] UniqueMalloc<T> MakeUniqueCalloc(std::size_t count) noexcept
{
    return UniqueMalloc<T>(static_cast<T*>(std::calloc(count, sizeof(T))));
}

template <typename Fn> class ScopeExit
{
public:
    explicit ScopeExit(Fn fn) noexcept(std::is_nothrow_move_constructible_v<Fn>)
        : m_fn(std::move(fn))
    {
    }

    ScopeExit(ScopeExit&& other) noexcept(std::is_nothrow_move_constructible_v<Fn>)
        : m_fn(std::move(other.m_fn)), m_active(std::exchange(other.m_active, false))
    {
    }

    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
    ScopeExit& operator=(ScopeExit&&) = delete;

    ~ScopeExit() noexcept
    {
        if (m_active)
        {
            m_fn();
        }
    }

    void Release() noexcept { m_active = false; }

private:
    Fn m_fn;
    bool m_active = true;
};

template <typename Fn> ScopeExit(Fn) -> ScopeExit<Fn>;

template <typename Fn> [[nodiscard]] auto MakeScopeExit(Fn&& fn)
{
    return ScopeExit<std::decay_t<Fn>>(std::forward<Fn>(fn));
}

template <typename Owner, typename T, void (*ReleaseFn)(Owner*, T*)> class BoundHandle
{
public:
    constexpr BoundHandle() noexcept = default;

    constexpr BoundHandle(Owner* owner, T* handle) noexcept
        : m_owner(handle != nullptr ? owner : nullptr), m_handle(handle)
    {
    }

    BoundHandle(BoundHandle&& other) noexcept
        : m_owner(std::exchange(other.m_owner, nullptr)),
          m_handle(std::exchange(other.m_handle, nullptr))
    {
    }

    BoundHandle& operator=(BoundHandle&& other) noexcept
    {
        if (this != &other)
        {
            Reset();
            m_owner = std::exchange(other.m_owner, nullptr);
            m_handle = std::exchange(other.m_handle, nullptr);
        }
        return *this;
    }

    BoundHandle(const BoundHandle&) = delete;
    BoundHandle& operator=(const BoundHandle&) = delete;

    ~BoundHandle() noexcept { Reset(); }

    void Reset(Owner* owner = nullptr, T* handle = nullptr) noexcept
    {
        if (m_owner != nullptr && m_handle != nullptr)
        {
            ReleaseFn(m_owner, m_handle);
        }
        m_owner = handle != nullptr ? owner : nullptr;
        m_handle = handle;
    }

    [[nodiscard]] T* Get() const noexcept { return m_handle; }

    [[nodiscard]] Owner* OwnerPtr() const noexcept { return m_owner; }

    [[nodiscard]] T* Release() noexcept
    {
        m_owner = nullptr;
        return std::exchange(m_handle, nullptr);
    }

    explicit operator bool() const noexcept { return m_handle != nullptr; }

    bool operator==(std::nullptr_t) const noexcept { return m_handle == nullptr; }

private:
    Owner* m_owner = nullptr;
    T* m_handle = nullptr;
};

}
