#include "kiln/core/frame_stats.hpp"

#include "kiln/core/alloc_tracker.hpp"
#include "kiln/core/log.hpp"

#include <algorithm>
#include <charconv>
#include <system_error>
#include <cstddef>

namespace kiln {

FrameStats::FrameStats(std::chrono::duration<double> interval) noexcept : interval_{interval}
{
    reset(Clock::now());
}

void FrameStats::record_frame(std::chrono::duration<double> interval, std::chrono::duration<double> work) noexcept
{
    ++frames_;
    frame_sum_ += interval.count();
    frame_max_ = std::max(frame_max_, interval.count());
    work_sum_ += work.count();
    work_max_ = std::max(work_max_, work.count());
}

void FrameStats::record_input_read(Clock::time_point when) noexcept
{
    if (input_read_) {
        input_gap_max_ = std::max(input_gap_max_, std::chrono::duration<double>{when - last_input_read_}.count());
    }
    last_input_read_ = when;
    input_read_ = true;
}

void FrameStats::record_gpu_time(std::chrono::duration<double> gpu) noexcept
{
    ++gpu_samples_;
    gpu_sum_ += gpu.count();
    gpu_max_ = std::max(gpu_max_, gpu.count());
}

void FrameStats::set_gpu_pass_names(std::span<const std::string_view> names) noexcept
{
    pass_count_ = std::min(names.size(), kMaxGpuPasses);
    std::copy_n(names.begin(), pass_count_, pass_names_.begin());
}

void FrameStats::record_gpu_pass_times(std::span<const double> seconds) noexcept
{
    ++pass_samples_;
    for (std::size_t i = 0; i < std::min(seconds.size(), pass_count_); ++i) {
        pass_sums_[i] += seconds[i];
    }
}

void FrameStats::record_allocations(std::uint64_t count, AllocationPhase phase) noexcept
{
    allocations_ += count;
    switch (phase) {
    case AllocationPhase::Steady:
        steady_allocations_ += count;
        total_steady_allocations_ += count;
        break;
    case AllocationPhase::WarmUp:
        total_warmup_allocations_ += count;
        break;
    case AllocationPhase::OneOff:
        total_one_off_allocations_ += count;
        break;
    }
}

void FrameStats::log_summary() const noexcept
{
    if (!heap_tracking_enabled()) {
        log::info("Heap allocations: not tracked in this build");
        return;
    }
    // tools/verify and cmake/run_check.cmake read the "{} in steady state over {} frames" part.
    log::info("Heap allocations in the frame loop: {} in steady state over {} frames ({} during warm-up, {} in "
              "one-off work)",
              total_steady_allocations_, total_steady_frames_, total_warmup_allocations_, total_one_off_allocations_);
}

void FrameStats::log_if_due(Clock::time_point now) noexcept
{
    const std::chrono::duration<double> elapsed = now - window_start_;
    if (elapsed < interval_) {
        return;
    }

    const double seconds = elapsed.count();
    const double frames = std::max(1.0, static_cast<double>(frames_));
    const double gpu_samples = std::max(1.0, static_cast<double>(gpu_samples_));
    last_ = Summary{.fps = frames_ / seconds,
                    .frame_avg_ms = frame_sum_ / frames * 1e3,
                    .frame_max_ms = frame_max_ * 1e3,
                    .work_avg_ms = work_sum_ / frames * 1e3,
                    .work_max_ms = work_max_ * 1e3,
                    .gpu_avg_ms = gpu_sum_ / gpu_samples * 1e3,
                    .gpu_max_ms = gpu_max_ * 1e3,
                    .ticks_per_second = ticks_ / seconds,
                    .input_gap_max_ms = input_gap_max_ * 1e3};
    if (pass_samples_ > 0) {
        for (std::size_t i = 0; i < pass_count_; ++i) {
            last_.gpu_pass_ms[i] = pass_sums_[i] / static_cast<double>(pass_samples_) * 1e3;
        }
    }

    // " (scene 0.012, tonemap 0.034 ms)", built in a fixed buffer with noexcept primitives: no allocation, and
    // log_if_due stays noexcept (std::format_to_n may throw). Text that doesn't fit is cut off.
    std::array<char, 160> passes{};
    std::size_t length = 0;
    const auto append_text = [&](std::string_view text) noexcept {
        const std::size_t count = std::min(text.size(), passes.size() - length);
        std::copy_n(text.begin(), count, passes.begin() + static_cast<std::ptrdiff_t>(length));
        length += count;
    };
    const auto append_ms = [&](double milliseconds) noexcept {
        char* const first = passes.data() + length;
        const auto [end, ec] = std::to_chars(first, passes.data() + passes.size(), milliseconds,
                                             std::chars_format::fixed, 3);
        if (ec == std::errc{}) {
            length = static_cast<std::size_t>(end - passes.data());
        }
    };
    if (pass_count_ > 0 && pass_samples_ > 0) {
        for (std::size_t i = 0; i < pass_count_; ++i) {
            append_text(i == 0 ? " (" : ", ");
            append_text(pass_names_[i]);
            append_text(" ");
            append_ms(last_.gpu_pass_ms[i]);
        }
        append_text(" ms)");
    }
    const std::string_view pass_text{passes.data(), length};

    // Allocations in this interval, or "n/a" when this build doesn't count them (sanitizer builds).
    std::array<char, 24> allocation_digits{};
    std::string_view allocation_text = "n/a";
    if (heap_tracking_enabled()) {
        const auto [end, ec] = std::to_chars(allocation_digits.data(),
                                             allocation_digits.data() + allocation_digits.size(), allocations_);
        if (ec == std::errc{}) {
            allocation_text = {allocation_digits.data(), end};
        }
    }

    log::debug("Frame stats: {:.1f} fps | frame avg {:.2f} ms, max {:.2f} ms | work avg {:.3f} ms, max {:.3f} ms | "
               "gpu avg {:.3f} ms{}, max {:.3f} ms | {:.0f} ticks/s, input gap max {:.2f} ms | heap allocs {}{}",
               last_.fps, last_.frame_avg_ms, last_.frame_max_ms, last_.work_avg_ms, last_.work_max_ms,
               last_.gpu_avg_ms, pass_text, last_.gpu_max_ms, last_.ticks_per_second, last_.input_gap_max_ms,
               allocation_text, dropped_.count() > 0.0 ? " | simulation fell behind" : "");
    if (steady_allocations_ > 0) {
        // Expected only on rare events (resize recreating the swapchain); anything else is a regression.
        log::warn("Frame loop: {} heap allocation(s) in steady-state frames in the last {:.1f} s",
                  steady_allocations_, seconds);
    }
    if (dropped_.count() > 0.0) {
        log::warn("Simulation dropped {:.1f} ms to catch up", dropped_.count() * 1e3);
    }
    reset(now);
}

void FrameStats::reset(Clock::time_point now) noexcept
{
    window_start_ = now;
    frames_ = 0;
    ticks_ = 0;
    frame_sum_ = 0.0;
    frame_max_ = 0.0;
    work_sum_ = 0.0;
    work_max_ = 0.0;
    gpu_samples_ = 0;
    gpu_sum_ = 0.0;
    gpu_max_ = 0.0;
    pass_samples_ = 0;
    allocations_ = 0;
    steady_allocations_ = 0;
    pass_sums_.fill(0.0);
    dropped_ = {};
    input_gap_max_ = 0.0; // the gap spanning the boundary counts in the interval it ends in
}

} // namespace kiln
