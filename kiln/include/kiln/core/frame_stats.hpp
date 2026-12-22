#pragma once

// Rolling frame statistics, summarized and logged at a fixed interval (default once per second).
// Records plain numbers only: no allocations. With heap tracking (alloc_tracker.hpp) it also counts heap
// allocations per loop iteration and warns when one happens in steady state.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace kiln {

// When a loop iteration's heap allocations happened: before the warm-up ended, in steady state, or in steady state
// during one-off work the game marked (LoopControl::mark_one_off()). Only Steady fails the zero-allocation check.
enum class AllocationPhase : std::uint8_t { WarmUp, Steady, OneOff };

class FrameStats {
public:
    using Clock = std::chrono::steady_clock;

    explicit FrameStats(std::chrono::duration<double> interval = std::chrono::seconds{1}) noexcept;

    // interval: time since the previous frame started; work: CPU time spent on the frame, excluding waits.
    void record_frame(std::chrono::duration<double> interval, std::chrono::duration<double> work) noexcept;
    void record_ticks(std::uint32_t ticks) noexcept { ticks_ += ticks; }
    void record_dropped_time(std::chrono::duration<double> dropped) noexcept { dropped_ += dropped; }
    // When the loop read input (pump_events() before a tick): the longest gap between two reads in the interval is
    // logged as "input gap max", the input-latency number pacing must not grow (PLAN 10.2l).
    void record_input_read(Clock::time_point when) noexcept;
    void record_gpu_time(std::chrono::duration<double> gpu) noexcept;

    // Per-pass GPU times, logged as "(scene x, tonemap y ms)". Names must outlive the stats (string literals);
    // at most kMaxGpuPasses are kept.
    static constexpr std::size_t kMaxGpuPasses = 8; // headroom over the renderer's seven passes (shadow..overlay)
    void set_gpu_pass_names(std::span<const std::string_view> names) noexcept;
    void record_gpu_pass_times(std::span<const double> seconds) noexcept;
    [[nodiscard]] std::span<const std::string_view> gpu_pass_names() const noexcept
    {
        return {pass_names_.data(), pass_count_};
    }

    // The last logged interval's numbers (log_if_due()), for an on-screen display such as the debug panel; all zero
    // until the first interval has passed. Times in milliseconds.
    struct Summary {
        double fps = 0.0;
        double frame_avg_ms = 0.0;
        double frame_max_ms = 0.0;
        double work_avg_ms = 0.0; // CPU time per frame, excluding waits
        double work_max_ms = 0.0;
        double gpu_avg_ms = 0.0;
        double gpu_max_ms = 0.0;
        std::array<double, kMaxGpuPasses> gpu_pass_ms{}; // averages, in gpu_pass_names() order
        double ticks_per_second = 0.0;
        double input_gap_max_ms = 0.0;
    };
    [[nodiscard]] const Summary& last() const noexcept { return last_; }

    // Heap allocations made during one loop iteration.
    void record_allocations(std::uint64_t count, AllocationPhase phase) noexcept;
    void record_steady_frame() noexcept { ++total_steady_frames_; }

    // Logs and resets the summary if the interval has elapsed.
    void log_if_due(Clock::time_point now) noexcept;
    // Logs whole-run totals (heap allocations in steady state); call once when the loop ends.
    void log_summary() const noexcept;

private:
    void reset(Clock::time_point now) noexcept;

    std::chrono::duration<double> interval_;
    Clock::time_point window_start_;
    std::uint32_t frames_ = 0;
    std::uint32_t ticks_ = 0;
    double frame_sum_ = 0.0;
    double frame_max_ = 0.0;
    double work_sum_ = 0.0;
    double work_max_ = 0.0;
    std::uint32_t gpu_samples_ = 0;
    double gpu_sum_ = 0.0;
    double gpu_max_ = 0.0;
    std::array<std::string_view, kMaxGpuPasses> pass_names_{};
    std::size_t pass_count_ = 0;
    std::uint32_t pass_samples_ = 0;
    std::array<double, kMaxGpuPasses> pass_sums_{};
    std::chrono::duration<double> dropped_{};
    Clock::time_point last_input_read_;
    bool input_read_ = false; // last_input_read_ is set (the first read has no gap)
    double input_gap_max_ = 0.0;
    std::uint64_t allocations_ = 0;        // this interval
    std::uint64_t steady_allocations_ = 0; // this interval, after warm-up
    std::uint64_t total_steady_allocations_ = 0;
    std::uint64_t total_warmup_allocations_ = 0;
    std::uint64_t total_one_off_allocations_ = 0;
    std::uint64_t total_steady_frames_ = 0;
    Summary last_;
};

} // namespace kiln
