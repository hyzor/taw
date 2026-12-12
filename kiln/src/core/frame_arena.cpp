#include "kiln/core/frame_arena.hpp"

#include "kiln/core/log.hpp"

#include <new>

namespace kiln {

FrameArena::FrameArena(std::size_t capacity)
    : capacity_{capacity},
      buffer_{std::make_unique_for_overwrite<std::byte[]>(capacity)}, // NOLINT(modernize-avoid-c-arrays)
      arena_{buffer_.get(), capacity, &upstream_}
{
}

void FrameArena::reset() noexcept
{
    if (const std::size_t overflow = upstream_.bytes(); overflow > 0) {
        log::warn("Frame arena overflowed: {} bytes from the heap beyond its {} bytes; raise its capacity",
                  overflow, capacity_);
    }
    // Returns the upstream blocks, then rebuilds the resource over the same buffer. release() alone does not
    // rewind into the initial buffer in the MSVC STL: it keeps bumping forward and falls back to upstream
    // chunks, which would consume the buffer within a few frames and then allocate on the heap every frame
    // (HANDBOOK F-035). Reconstructing guarantees the rewind on every standard library.
    arena_.release();
    upstream_.clear();
    arena_.~monotonic_buffer_resource();
    new (&arena_) std::pmr::monotonic_buffer_resource{buffer_.get(), capacity_, &upstream_};
}

void* FrameArena::CountingUpstream::do_allocate(std::size_t bytes, std::size_t alignment)
{
    bytes_ += bytes;
    return std::pmr::new_delete_resource()->allocate(bytes, alignment);
}

void FrameArena::CountingUpstream::do_deallocate(void* p, std::size_t bytes, std::size_t alignment)
{
    std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
}

bool FrameArena::CountingUpstream::do_is_equal(const std::pmr::memory_resource& other) const noexcept
{
    return this == &other;
}

} // namespace kiln
