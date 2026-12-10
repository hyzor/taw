#include "kiln/core/alloc_tracker.hpp"

#include <atomic>

namespace kiln {
namespace {

// Relaxed: only the count matters, not ordering with other memory operations.
std::atomic<std::uint64_t> g_allocations{0};

} // namespace

std::uint64_t heap_allocation_count() noexcept
{
    return g_allocations.load(std::memory_order_relaxed);
}

void detail::count_heap_allocation() noexcept
{
    g_allocations.fetch_add(1, std::memory_order_relaxed);
}

} // namespace kiln
