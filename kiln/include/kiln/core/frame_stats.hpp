#pragma once

// Rolling frame statistics, summarized and logged at a fixed interval (default once per second).
// Records plain numbers only: no allocations.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace kiln {

class FrameStats {
public:
    using Clock = std::chrono::steady_clock;

    explicit FrameStats(std::chrono::duration<double> interval = std::chrono::seconds{1}) noexcept;

    // interval: time since the previous frame started; work: CPU time spent on the frame, excluding waits.
    void record_frame(std::chrono::duration<double> interval, std::chrono::duration<double> work) noexcept;
    void record_ticks(std::uint32_t ticks) noexcept { ticks_ += ticks; }
    void record_dropped_time(std::chrono::duration<double> dropped) noexcept { dropped_ += dropped; }
    void record_gpu_time(std::chrono::duration<double> gpu) noexcept;

    // Per-pass GPU times, logged as "(scene x, tonemap y ms)". Names must outlive the stats (string literals);
    // at most kMaxGpuPasses are kept.
    static constexpr std::size_t kMaxGpuPasses = 4;
    void set_gpu_pass_names(std::span<const std::string_view> names) noexcept;
    void record_gpu_pass_times(std::span<const double> seconds) noexcept;

    // Logs and resets the summary if the interval has elapsed.
    void log_if_due(Clock::time_point now) noexcept;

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
};

} // namespace kiln
