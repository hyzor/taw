#pragma once

// Per-frame scratch memory (HANDBOOK A-013, A-035): a std::pmr::monotonic_buffer_resource over one buffer allocated
// up front, released at the start of every frame. Frame-lifetime containers (draw lists, ...) use it through
// std::pmr, so the frame loop allocates no heap memory. If a frame needs more than the buffer, the arena falls back to
// the heap through a counting upstream and reset() warns, naming the size to configure.
//
// The game loop owns one and passes it to render() (FrameContext::arena). Memory from it is valid until the next
// reset(), i.e. for the rest of the frame.

#include <cstddef>
#include <memory>
#include <memory_resource>

namespace kiln {

class FrameArena {
public:
    explicit FrameArena(std::size_t capacity);

    // Holds pointers into itself: not copyable or movable.
    FrameArena(const FrameArena&) = delete;
    FrameArena& operator=(const FrameArena&) = delete;
    FrameArena(FrameArena&&) = delete;
    FrameArena& operator=(FrameArena&&) = delete;
    ~FrameArena() = default;

    [[nodiscard]] std::pmr::memory_resource* resource() noexcept { return &arena_; }

    // Frees everything allocated since the last reset. Warns (once per reset) if the buffer overflowed.
    void reset() noexcept;

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    // Heap bytes requested beyond the buffer since the last reset.
    [[nodiscard]] std::size_t overflow_bytes() const noexcept { return upstream_.bytes(); }

private:
    // Forwards to the default (heap) resource and counts what it hands out.
    class CountingUpstream final : public std::pmr::memory_resource {
    public:
        [[nodiscard]] std::size_t bytes() const noexcept { return bytes_; }
        void clear() noexcept { bytes_ = 0; }

    private:
        void* do_allocate(std::size_t bytes, std::size_t alignment) override;
        void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override;
        [[nodiscard]] bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override;

        std::size_t bytes_ = 0;
    };

    std::size_t capacity_;
    std::unique_ptr<std::byte[]> buffer_; // NOLINT(modernize-avoid-c-arrays): a raw byte buffer is the point
    CountingUpstream upstream_;
    std::pmr::monotonic_buffer_resource arena_; // declared last: uses buffer_ and upstream_
};

} // namespace kiln
