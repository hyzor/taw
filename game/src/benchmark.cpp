#include "benchmark.hpp"

#include <kiln/core/assert.hpp>

#include <algorithm>
#include <format>
#include <iterator>

namespace taw {

double BenchmarkResult::fps() const noexcept
{
    return frame_seconds > 0.0 ? static_cast<double>(frames) / frame_seconds : 0.0;
}

double BenchmarkResult::frame_ms() const noexcept
{
    return frames > 0 ? 1000.0 * frame_seconds / static_cast<double>(frames) : 0.0;
}

double BenchmarkResult::gpu_ms() const noexcept
{
    return gpu_samples > 0 ? 1000.0 * gpu_seconds / static_cast<double>(gpu_samples) : 0.0;
}

double BenchmarkResult::pass_ms(std::size_t pass) const noexcept
{
    return gpu_samples > 0 && pass < pass_seconds.size()
               ? 1000.0 * pass_seconds[pass] / static_cast<double>(gpu_samples)
               : 0.0;
}

Benchmark::Benchmark(std::size_t views, BenchmarkTimes times) : times_{times}, results_(views)
{
    KILN_ASSERT(views > 0, "a benchmark needs at least one view");
    KILN_ASSERT(times.settle >= 0.0 && times.hold > times.settle, "each view must be measured for some time");
}

namespace {

// frame_tag() layout: bit 0 = measured (past the settle period), bits 1-16 = view, bits 32-63 = run.
constexpr std::uint64_t kMeasuredBit = 1;
constexpr int kViewShift = 1;
constexpr std::uint64_t kViewMask = 0xffff;
constexpr int kRunShift = 32;

} // namespace

Benchmark::Step Benchmark::frame(double frame_seconds, const BenchmarkGpuSample* gpu) noexcept
{
    if (finished_) {
        return Step::Finished;
    }
    if (gpu != nullptr) {
        record_gpu(*gpu); // by its tag: the view and run it was rendered in, whenever it arrives
    }
    if (!started_) {
        started_ = true;
        return Step::NextView;
    }
    if (capturing_) {
        // Unmeasured, and no stall restart: the capture frame itself is slow (the copy, the PNG write).
        if (!captured_) {
            return Step::Hold;
        }
        capturing_ = false;
        captured_ = false;
        return leave_view();
    }
    if (frame_seconds > times_.max_frame) {
        restart();
        return Step::Restart;
    }
    if (draining_ > 0) {
        if (--draining_ == 0) {
            finished_ = true;
            return Step::Finished;
        }
        return Step::Hold;
    }
    elapsed_ += frame_seconds;
    if (elapsed_ > times_.settle) {
        BenchmarkResult& r = results_[view_];
        ++r.frames;
        r.frame_seconds += frame_seconds;
    }
    if (elapsed_ < times_.hold) {
        return Step::Hold;
    }
    if (times_.capture) {
        capturing_ = true;
        return Step::Capture;
    }
    return leave_view();
}

Benchmark::Step Benchmark::leave_view() noexcept
{
    if (view_ + 1 == results_.size()) {
        if (times_.drain_frames == 0) {
            finished_ = true;
            return Step::Finished;
        }
        draining_ = times_.drain_frames;
        return Step::Hold;
    }
    ++view_;
    elapsed_ = 0.0;
    return Step::NextView;
}

std::uint64_t Benchmark::frame_tag() const noexcept
{
    const bool measured = started_ && !finished_ && !capturing_ && draining_ == 0 && elapsed_ > times_.settle;
    const std::uint64_t view = static_cast<std::uint64_t>(view_) & kViewMask;
    return (static_cast<std::uint64_t>(run_) << kRunShift) | (view << kViewShift) | (measured ? kMeasuredBit : 0);
}

void Benchmark::record_gpu(const BenchmarkGpuSample& gpu) noexcept
{
    const auto run = static_cast<std::uint32_t>(gpu.tag >> kRunShift);
    const auto view = static_cast<std::size_t>((gpu.tag >> kViewShift) & kViewMask);
    if ((gpu.tag & kMeasuredBit) == 0 || run != run_ || view >= results_.size()) {
        return; // a settle-period frame, a frame from before a restart, or an untagged one
    }
    BenchmarkResult& r = results_[view];
    ++r.gpu_samples;
    r.gpu_seconds += gpu.total;
    const std::size_t count = std::min(gpu.passes.size(), r.pass_seconds.size());
    for (std::size_t i = 0; i < count; ++i) {
        r.pass_seconds[i] += gpu.passes[i];
    }
}

void Benchmark::restart() noexcept
{
    if (!started_ || finished_) {
        return;
    }
    std::ranges::fill(results_, BenchmarkResult{});
    view_ = 0;
    elapsed_ = 0.0;
    draining_ = 0;
    capturing_ = false;
    captured_ = false;
    ++run_;
}

void Benchmark::capture_done() noexcept
{
    captured_ = capturing_;
}

std::string format_benchmark_table(std::span<const std::string> view_names, std::span<const BenchmarkResult> results,
                                   std::span<const std::string_view> pass_names)
{
    const std::size_t passes = std::min(pass_names.size(), BenchmarkResult{}.pass_seconds.size());
    std::string table = "| View | fps | frame ms | gpu ms |";
    std::string rule = "|---|---|---|---|";
    for (std::size_t i = 0; i < passes; ++i) {
        std::format_to(std::back_inserter(table), " {} |", pass_names[i]);
        rule += "---|";
    }
    table += '\n';
    table += rule;
    table += '\n';
    for (std::size_t v = 0; v < results.size(); ++v) {
        const BenchmarkResult& r = results[v];
        const std::string_view name = v < view_names.size() ? std::string_view{view_names[v]} : std::string_view{"?"};
        std::format_to(std::back_inserter(table), "| {} | {:.1f} | {:.2f} | {:.3f} |", name, r.fps(), r.frame_ms(),
                       r.gpu_ms());
        for (std::size_t i = 0; i < passes; ++i) {
            std::format_to(std::back_inserter(table), " {:.3f} |", r.pass_ms(i));
        }
        table += '\n';
    }
    return table;
}

} // namespace taw
