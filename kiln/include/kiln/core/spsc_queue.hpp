#pragma once

// A fixed-capacity, lock-free queue for one producer thread and one consumer thread (e.g. the game thread posting
// sound triggers to the audio callback). No allocation after construction; push() fails when full instead of blocking.

#include <array>
#include <atomic>
#include <cstddef>
#include <optional>
#include <type_traits>

namespace kiln {

template <class T, std::size_t Capacity>
class SpscQueue {
    static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0, "Capacity is a power of two");
    static_assert(std::is_trivially_copyable_v<T>);

public:
    // Producer thread only. False (and nothing queued) when the queue is full.
    bool push(const T& value) noexcept
    {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail - head_.load(std::memory_order_acquire) == Capacity) {
            return false;
        }
        slots_[tail & (Capacity - 1)] = value;
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    // Consumer thread only. The oldest value, or nothing when the queue is empty.
    std::optional<T> pop() noexcept
    {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head == tail_.load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        const T value = slots_[head & (Capacity - 1)];
        head_.store(head + 1, std::memory_order_release);
        return value;
    }

private:
    std::array<T, Capacity> slots_{};
    // Monotonic counters (wrapping is harmless: only their difference and low bits are used), on separate cache
    // lines so the two threads don't contend.
    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
};

} // namespace kiln
