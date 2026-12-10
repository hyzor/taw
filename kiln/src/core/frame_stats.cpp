#include "kiln/core/frame_stats.hpp"

#include "kiln/core/log.hpp"

#include <algorithm>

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

void FrameStats::record_gpu_time(std::chrono::duration<double> gpu) noexcept
{
    ++gpu_samples_;
    gpu_sum_ += gpu.count();
    gpu_max_ = std::max(gpu_max_, gpu.count());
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
    log::debug("Frame stats: {:.1f} fps | frame avg {:.2f} ms, max {:.2f} ms | work avg {:.3f} ms, max {:.3f} ms | "
               "gpu avg {:.3f} ms, max {:.3f} ms | {:.0f} ticks/s{}",
               frames_ / seconds, frame_sum_ / frames * 1e3, frame_max_ * 1e3, work_sum_ / frames * 1e3,
               work_max_ * 1e3, gpu_sum_ / gpu_samples * 1e3, gpu_max_ * 1e3, ticks_ / seconds,
               dropped_.count() > 0.0 ? " | simulation fell behind" : "");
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
    dropped_ = {};
}

} // namespace kiln
