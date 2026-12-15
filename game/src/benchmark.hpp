#pragma once

// Benchmark runs (PLAN 10.2i, `taw --benchmark`): a level's fixed [[view]]s shown one after another, each held for a
// set time. After a settle period per view (GPU clocks ramp, the reflection probe recaptures), frame and GPU times
// are averaged per view; at the end one table goes to the log, in docs/PERF.md's row format. Plain bookkeeping on numbers
// fed in by the game: no GPU, no allocation per frame, so the self tests can drive it with synthetic frames.
//
// GPU times arrive frames after the frame they measure, so each frame is begun with frame_tag() (the renderer hands
// the tag back with its times, kiln::GpuFrameTimes::tag): a sample counts towards the view it was rendered in, and
// only if that frame was past its view's settle period in the current run.
//
// With BenchmarkTimes::capture, each view ends with a screenshot (slice 2): frame() answers Step::Capture once its hold
// is over, then holds the view, unmeasured, until the game reports the image with capture_done(). The same runner
// drives `taw --screenshots` (short holds, no stall restarts, its timings unused).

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
    // A longer frame means rendering was interrupted (a stall, a minimized window): the whole run starts over from
    // view 0 rather than count the gap. The benchmark therefore needs more than 2 fps (it runs uncapped by default).
    double max_frame = 0.5;
    // After the last view, this many more frames are shown unmeasured, so the GPU times of its last measured frames
    // (still in flight, kiln::Renderer::kFramesInFlight) arrive before the results are final.
    std::uint32_t drain_frames = 4;
    bool capture = false; // end each view with Step::Capture (a screenshot), then wait for capture_done()
};

// One view's averages, over the frames after the settle period.
struct BenchmarkResult {
    std::uint32_t frames = 0;
    double frame_seconds = 0.0;      // sum of frame intervals
    std::uint32_t gpu_samples = 0;   // measured frames whose GPU times arrived
    double gpu_seconds = 0.0;        // sum of GPU frame times
    std::array<double, 8> pass_seconds{}; // sums per GPU pass, in the renderer's pass order

    [[nodiscard]] double fps() const noexcept;
    [[nodiscard]] double frame_ms() const noexcept;
    [[nodiscard]] double gpu_ms() const noexcept;
    [[nodiscard]] double pass_ms(std::size_t pass) const noexcept;
};

// GPU times of one earlier frame (seconds), with the frame_tag() that frame was begun with.
struct BenchmarkGpuSample {
    double total = 0.0;
    std::span<const double> passes;
    std::uint64_t tag = 0;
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
        Capture,  // view()'s hold is over: capture the coming frame, then call capture_done() (BenchmarkTimes::capture)
    };

    // One rendered frame: its interval and, when the renderer reported one, an earlier frame's GPU times. The first
    // call starts view 0 and measures nothing.
    [[nodiscard]] Step frame(double frame_seconds, const BenchmarkGpuSample* gpu) noexcept;

    // The tag to begin the next frame with (after frame()): the run, the view and whether the frame is measured.
    [[nodiscard]] std::uint64_t frame_tag() const noexcept;

    // The capture asked for by Step::Capture is saved, or has failed: the run moves on with the next frame().
    void capture_done() noexcept;
    [[nodiscard]] bool capturing() const noexcept { return capturing_; }

    // Starts the whole run over from view 0, dropping every result so far (the render size changed, the window was
    // minimized), so every row is measured from the same setup at one size; show view() again afterwards. A no-op
    // before the start and after the end.
    void restart() noexcept;

    [[nodiscard]] std::size_t view() const noexcept { return view_; }
    [[nodiscard]] bool finished() const noexcept { return finished_; }
    [[nodiscard]] std::span<const BenchmarkResult> results() const noexcept { return results_; }

private:
    void record_gpu(const BenchmarkGpuSample& gpu) noexcept;
    // The view's time is over (and its capture done): the next view, the drain or the end.
    [[nodiscard]] Step leave_view() noexcept;

    BenchmarkTimes times_;
    std::vector<BenchmarkResult> results_;
    std::size_t view_ = 0;
    double elapsed_ = 0.0;  // in the current view
    std::uint32_t run_ = 1; // counts restarts, so samples from frames before one are dropped (tag 0 never matches)
    std::uint32_t draining_ = 0; // frames left to collect the last view's GPU times; 0 while measuring
    bool started_ = false;
    bool finished_ = false;
    bool capturing_ = false;    // Step::Capture answered, capture_done() not yet called
    bool captured_ = false;     // capture_done() called: the next frame() leaves the view
};

// The results as a Markdown table, one row per view: fps, frame and GPU ms, and each pass's ms (`pass_names`, at
// most BenchmarkResult::pass_seconds.size()).
[[nodiscard]] std::string format_benchmark_table(std::span<const std::string> view_names,
                                                 std::span<const BenchmarkResult> results,
                                                 std::span<const std::string_view> pass_names);

} // namespace taw
