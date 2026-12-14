#pragma once

// Benchmark runs (PLAN 10.2i, `taw --benchmark`): a level's fixed [[view]]s shown one after another, each held for a
// set time. After a settle period per view (GPU clocks ramp, the reflection probe recaptures, GPU timings from the
// previous view drain), frame and GPU times are averaged per view; at the end one table goes to the log, in
// PERF.md's row format. Plain bookkeeping on numbers fed in by the game: no GPU, no allocation per frame, so the self
// tests can drive it with synthetic frames.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace taw {

struct BenchmarkTimes {
    double settle = 1.0; // seconds at the start of each view that are not measured
    double hold = 4.0;   // seconds each view is shown, settle included
    // GPU times arrive some frames after their submission (the renderer's frames in flight): a sample counts only
    // after this many frames of the current view, so one from the previous view never lands in it, whatever the
    // frame rate.
    std::uint32_t gpu_lag_frames = 8;
    // A longer frame means rendering was interrupted (minimized window, a stall): the whole run starts over from
    // view 0 rather than count the gap. The benchmark therefore needs more than 2 fps (it runs uncapped by default).
    double max_frame = 0.5;
};

// One view's averages, over the frames after the settle period.
struct BenchmarkResult {
    std::uint32_t frames = 0;
    double frame_seconds = 0.0;      // sum of frame intervals
    std::uint32_t gpu_samples = 0;   // frames that reported GPU times
    double gpu_seconds = 0.0;        // sum of GPU frame times
    std::array<double, 8> pass_seconds{}; // sums per GPU pass, in the renderer's pass order

    [[nodiscard]] double fps() const noexcept;
    [[nodiscard]] double frame_ms() const noexcept;
    [[nodiscard]] double gpu_ms() const noexcept;
    [[nodiscard]] double pass_ms(std::size_t pass) const noexcept;
};

class Benchmark {
public:
    // `views` views (at least one), timed by `times`.
    Benchmark(std::size_t views, BenchmarkTimes times);

    enum class Step : std::uint8_t {
        Hold,     // keep showing the current view
        NextView, // show view() from now on (also the first call's answer: view 0)
        Finished, // every view has been measured: results() are final
        Restart,  // rendering was interrupted: everything measured so far is dropped, show view() (0) again
    };

    // One rendered frame: its interval and, when the renderer reported them, the GPU frame time and per-pass times
    // (seconds). The first call starts view 0 and measures nothing.
    [[nodiscard]] Step frame(double frame_seconds, const double* gpu_seconds, std::span<const double> passes) noexcept;

    // Starts the whole run over from view 0, dropping every result so far (e.g. the render size changed, so all rows
    // share one size); show view() again afterwards. A no-op before the start and after the end.
    void restart() noexcept;

    [[nodiscard]] std::size_t view() const noexcept { return view_; }
    [[nodiscard]] bool finished() const noexcept { return finished_; }
    [[nodiscard]] std::span<const BenchmarkResult> results() const noexcept { return results_; }

private:
    BenchmarkTimes times_;
    std::vector<BenchmarkResult> results_;
    std::size_t view_ = 0;
    double elapsed_ = 0.0;        // in the current view
    std::uint32_t view_frames_ = 0; // frames of the current view so far
    bool started_ = false;
    bool finished_ = false;
};

// The results as a Markdown table, one row per view: fps, frame and GPU ms, and each pass's ms (`pass_names`, at
// most BenchmarkResult::pass_seconds.size()).
[[nodiscard]] std::string format_benchmark_table(std::span<const std::string> view_names,
                                                 std::span<const BenchmarkResult> results,
                                                 std::span<const std::string_view> pass_names);

} // namespace taw
