#include "core/arena.h"

#include <cstddef>
#include <memory>

namespace core
{
namespace
{
struct SharedScratchPool
{
    std::unique_ptr<HeapArena> heap;
    Arena empty;
    std::size_t users = 0U;
};

SharedScratchPool& Pool() noexcept
{
    static SharedScratchPool s_pool;
    return s_pool;
}

} // namespace

void ScratchLease::Acquire() noexcept
{
    if (m_held)
    {
        return;
    }
    SharedScratchPool& pool = Pool();
    if (pool.users == 0U)
    {
        pool.heap = std::make_unique<HeapArena>(kSharedScratchArenaBytes);
    }
    ++pool.users;
    m_held = true;
}

void ScratchLease::Release() noexcept
{
    if (!m_held)
    {
        return;
    }
    m_held = false;
    SharedScratchPool& pool = Pool();
    if (pool.users == 0U)
    {
        return;
    }
    --pool.users;
    if (pool.users == 0U)
    {
        pool.heap.reset();
    }
}

Arena& SharedScratchArena() noexcept
{
    SharedScratchPool& pool = Pool();
    return pool.heap != nullptr ? pool.heap->Get() : pool.empty;
}

std::size_t SharedScratchUserCount() noexcept
{
    return Pool().users;
}

std::size_t SharedScratchCapacity() noexcept
{
    const SharedScratchPool& pool = Pool();
    return pool.heap != nullptr ? pool.heap->Get().Capacity() : 0U;
}

} // namespace core
