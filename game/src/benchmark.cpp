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

Benchmark::Step Benchmark::frame(double frame_seconds, const double* gpu_seconds,
                                 std::span<const double> passes) noexcept
{
    if (finished_) {
        return Step::Finished;
    }
    if (!started_) {
        started_ = true;
        return Step::NextView;
    }
    if (frame_seconds > times_.max_frame) {
        restart();
        return Step::Restart;
    }
    elapsed_ += frame_seconds;
    ++view_frames_;
    if (elapsed_ > times_.settle) {
        BenchmarkResult& r = results_[view_];
        ++r.frames;
        r.frame_seconds += frame_seconds;
        if (gpu_seconds != nullptr && view_frames_ > times_.gpu_lag_frames) {
            ++r.gpu_samples;
            r.gpu_seconds += *gpu_seconds;
            const std::size_t count = std::min(passes.size(), r.pass_seconds.size());
            for (std::size_t i = 0; i < count; ++i) {
                r.pass_seconds[i] += passes[i];
            }
        }
    }
    if (elapsed_ < times_.hold) {
        return Step::Hold;
    }
    if (view_ + 1 == results_.size()) {
        finished_ = true;
        return Step::Finished;
    }
    ++view_;
    elapsed_ = 0.0;
    view_frames_ = 0;
    return Step::NextView;
}

void Benchmark::restart() noexcept
{
    if (!started_ || finished_) {
        return;
    }
    std::ranges::fill(results_, BenchmarkResult{});
    view_ = 0;
    elapsed_ = 0.0;
    view_frames_ = 0;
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
