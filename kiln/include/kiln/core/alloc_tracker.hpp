#pragma once

// Heap allocation counting (HANDBOOK A-032). With KILN_TRACK_ALLOCATIONS, Kiln replaces the global operator new
// and operator delete (src/core/new_delete.cpp, compiled into each executable) with versions that count
// allocations. The game loop uses the count to report allocations per frame and to warn when a steady-state
// frame allocates. Covers C++ allocations only; C libraries and drivers calling malloc directly aren't counted.

#include <cstdint>

namespace kiln {

// True if this build counts allocations (all builds except Debug with sanitizers).
[[nodiscard]] constexpr bool heap_tracking_enabled() noexcept
{
#if defined(KILN_TRACK_ALLOCATIONS)
    return true;
#else
    return false;
#endif
}

// Number of operator new calls since the program started (0 without tracking). Thread-safe.
[[nodiscard]] std::uint64_t heap_allocation_count() noexcept;

namespace detail {
void count_heap_allocation() noexcept;
}

} // namespace kiln
