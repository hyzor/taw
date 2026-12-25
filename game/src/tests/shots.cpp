// Self tests: the benchmark's views and screenshots.

#include "tests/support.hpp"

#include "benchmark.hpp"
#include "shots.hpp"

#include <kiln/core/log.hpp>


#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace taw::tests {
namespace {

// The benchmark runner on synthetic frames (PLAN 10.2i): view order, the settle period left out, GPU samples
// attributed by their frame's tag, exact averages, restarts.
void test_benchmark(Checker& c)
{
    kiln::log::info("Taw self test: benchmark runner");
    constexpr double kFrame = 1.0 / 128.0; // 128 fps: exact in binary, so the frame counts below are exact
    const std::array<double, 5> passes{0.001, 0.002, 0.003, 0.004, 0.005};
    const auto sample = [&](std::uint64_t tag) { return BenchmarkGpuSample{.total = 0.015, .passes = passes, .tag = tag}; };

    // Each frame's GPU times arrive with the next call, tagged as the frame was begun (like the renderer, one later).
    Benchmark benchmark{2, BenchmarkTimes{.settle = 1.0, .hold = 4.0}};
    c.check(benchmark.frame(kFrame, nullptr) == Benchmark::Step::NextView && benchmark.view() == 0,
            "the first frame starts view 0");
    std::uint64_t previous_tag = benchmark.frame_tag();
    int frames = 0;
    Benchmark::Step step = Benchmark::Step::Hold;
    while (step == Benchmark::Step::Hold && frames < 1000) {
        ++frames;
        const BenchmarkGpuSample gpu = sample(previous_tag);
        step = benchmark.frame(kFrame, &gpu);
        previous_tag = benchmark.frame_tag();
    }
    c.check(step == Benchmark::Step::NextView && benchmark.view() == 1 && frames == 512,
            std::format("a view is held for its time, then the next starts ({} frames at 128 fps)", frames));
    const BenchmarkResult& r0 = benchmark.results()[0];
    // Frames 129-512 end after the settle second; the GPU times of frames 129-511 arrived in view 0 (512's is view 1's
    // first frame, untagged as measured).
    c.check(r0.frames == 384 && r0.gpu_samples == 383,
            std::format("the settle second is left out ({} frames, {} GPU samples measured)", r0.frames,
                        r0.gpu_samples));
    c.check(std::abs(r0.fps() - 128.0) < 1e-9 && std::abs(r0.frame_ms() - 7.8125) < 1e-9 &&
                std::abs(r0.gpu_ms() - 15.0) < 1e-9 && std::abs(r0.pass_ms(1) - 2.0) < 1e-9 &&
                std::abs(r0.pass_ms(4) - 5.0) < 1e-9,
            "averages are per measured frame and per GPU sample");

    // A late sample counts towards the view it was rendered in; a settle-period one towards none.
    Benchmark tagged{2, BenchmarkTimes{.settle = 0.5, .hold = 1.0}};
    (void)tagged.frame(kFrame, nullptr);
    std::uint64_t measured_view0 = 0;
    while (tagged.view() == 0) {
        (void)tagged.frame(kFrame, nullptr);
        if ((tagged.frame_tag() & 1U) != 0 && tagged.view() == 0) {
            measured_view0 = tagged.frame_tag();
        }
    }
    const std::uint64_t settling_view1 = tagged.frame_tag();
    const std::uint32_t before = tagged.results()[0].gpu_samples;
    const BenchmarkGpuSample from_view0 = sample(measured_view0);
    const BenchmarkGpuSample from_settle = sample(settling_view1);
    (void)tagged.frame(kFrame, &from_view0);
    (void)tagged.frame(kFrame, &from_settle);
    c.check(measured_view0 != 0 && tagged.results()[0].gpu_samples == before + 1 && tagged.results()[1].gpu_samples == 0,
            "a GPU sample counts towards the view its frame was rendered in, a settle-period one towards none");

    // An interrupted render (a minimized window, a stall) arrives as one long frame: the whole run starts over from
    // view 0, and samples from frames before the restart are dropped.
    const BenchmarkGpuSample stale = sample(measured_view0);
    const Benchmark::Step after_gap = tagged.frame(5.0, nullptr);
    (void)tagged.frame(kFrame, &stale);
    c.check(after_gap == Benchmark::Step::Restart && tagged.view() == 0 && tagged.results()[0].frames == 0 &&
                tagged.results()[0].gpu_samples == 0 && tagged.results()[1].frames == 0 && !tagged.finished(),
            "a long gap restarts the whole run from view 0, and samples from before it are dropped");
    tagged.restart();
    c.check(tagged.view() == 0 && tagged.results()[0].frames == 0, "restart() drops every result so far");

    while (step != Benchmark::Step::Finished && frames < 2000) {
        ++frames;
        step = benchmark.frame(kFrame, nullptr);
    }
    c.check(step == Benchmark::Step::Finished && benchmark.finished() &&
                benchmark.frame(kFrame, nullptr) == Benchmark::Step::Finished && (benchmark.frame_tag() & 1U) == 0,
            "after the last view the run is finished, and stays so");
    // After the last view a few unmeasured frames collect its last GPU times before the results are final.
    Benchmark draining{1, BenchmarkTimes{.settle = 0.0, .hold = 0.25, .drain_frames = 4}};
    (void)draining.frame(kFrame, nullptr);
    std::uint64_t last_measured = 0;
    Benchmark::Step drain_step = Benchmark::Step::Hold;
    int drain_calls = 0;
    std::uint32_t frames_at_end = 0;
    while (drain_step != Benchmark::Step::Finished && drain_calls < 100) {
        ++drain_calls;
        const bool was_measuring = (draining.frame_tag() & 1U) != 0;
        if (was_measuring) {
            last_measured = draining.frame_tag();
        }
        const BenchmarkGpuSample late = sample(last_measured);
        drain_step = draining.frame(kFrame, was_measuring ? nullptr : &late);
        if (was_measuring) {
            frames_at_end = draining.results()[0].frames;
        }
    }
    c.check(drain_step == Benchmark::Step::Finished && draining.results()[0].frames == frames_at_end &&
                draining.results()[0].gpu_samples >= 1,
            "the last view's late GPU times are collected after it, without counting more frames");
    // A stall while draining is still a stall: the run starts over rather than finishing.
    // Hold 0.25 s = 32 frames of 1/128 s after the first call; the 32nd ends the view and starts the drain.
    Benchmark stalled{1, BenchmarkTimes{.settle = 0.0, .hold = 0.25, .drain_frames = 4}};
    (void)stalled.frame(kFrame, nullptr);
    for (int i = 0; i < 32; ++i) {
        (void)stalled.frame(kFrame, nullptr);
    }
    const bool draining_now =
        stalled.results()[0].frames > 0 && (stalled.frame_tag() & 1U) == 0 && !stalled.finished();
    c.check(draining_now, "the benchmark drains after its last view (measured frames, no longer measuring)");
    c.check(draining_now && stalled.frame(1.0, nullptr) == Benchmark::Step::Restart &&
                stalled.results()[0].frames == 0 && !stalled.finished(),
            "a stall while collecting the last GPU times restarts the run");

    const std::array<std::string, 2> names{"first", "second"};
    const std::array<std::string_view, 2> pass_names{"shadow", "probe"};
    const std::string table = format_benchmark_table(names, benchmark.results(), pass_names);
    c.check(table.starts_with("| View | fps | frame ms | gpu ms | shadow | probe |\n|---|---|---|---|---|---|\n") &&
                table.find("| first | 128.0 | ") != std::string::npos &&
                table.find(" | 15.000 | 1.000 | 2.000 |\n") != std::string::npos &&
                table.find("| second |") != std::string::npos,
            "the table has a header, a rule and one row per view");
}

// A view run with captures: each view ends with Step::Capture and waits, unmeasured, until capture_done().
void test_benchmark_capture(Checker& c)
{
    constexpr double kFrame = 1.0 / 128.0;
    Benchmark run{2, BenchmarkTimes{.settle = 0.0, .hold = 0.25, .drain_frames = 0, .capture = true}};
    (void)run.frame(kFrame, nullptr); // starts view 0
    Benchmark::Step step = Benchmark::Step::Hold;
    int frames = 0;
    while (step == Benchmark::Step::Hold && frames < 1000) {
        step = run.frame(kFrame, nullptr);
        ++frames;
    }
    c.check(step == Benchmark::Step::Capture && run.capturing() && run.view() == 0 && frames == 32,
            "a view's hold ends with Step::Capture (32 frames of 1/128 s for 0.25 s)");
    const std::uint32_t measured = run.results()[0].frames;
    bool held = true;
    for (int i = 0; i < 10; ++i) {
        held = held && run.frame(1.0, nullptr) == Benchmark::Step::Hold && (run.frame_tag() & 1U) == 0;
    }
    c.check(held && run.results()[0].frames == measured && run.view() == 0,
            "while the capture is awaited the view is held, unmeasured, even through long frames");
    run.capture_done();
    c.check(run.frame(kFrame, nullptr) == Benchmark::Step::NextView && run.view() == 1 && !run.capturing(),
            "capture_done() moves on to the next view");
    step = Benchmark::Step::Hold;
    while (step == Benchmark::Step::Hold && frames < 2000) {
        step = run.frame(kFrame, nullptr);
        ++frames;
    }
    run.restart();
    c.check(step == Benchmark::Step::Capture && !run.capturing() && run.view() == 0,
            "a restart drops an awaited capture and starts over at view 0");
    run.capture_done(); // not capturing: no effect
    c.check(run.frame(kFrame, nullptr) == Benchmark::Step::Hold, "capture_done() without a capture does nothing");
    while (step != Benchmark::Step::Finished && frames < 5000) {
        step = run.frame(kFrame, nullptr);
        if (step == Benchmark::Step::Capture) {
            run.capture_done();
        }
        ++frames;
    }
    c.check(step == Benchmark::Step::Finished, "the run finishes once the last view's capture is done");
}

// The screenshot directories stay bounded: latest/ and previous/ per view run, the newest N manual shots, and only
// .png files are ever deleted.
void test_shots(Checker& c)
{
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() /
                          std::format("taw-shots-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    const auto touch = [](const fs::path& path) { std::ofstream{path} << "x"; };
    std::error_code ignored;
    // Claim the fixture directory exclusively: a name collision fails the test instead of recursively cleaning
    // up a preexisting same-named directory at the end.
    if (!fs::create_directory(root, ignored) || ignored) {
        c.check(false, "shots test fixture directory claimed");
        return;
    }
    auto first = start_view_run_directory(root);
    c.check(first && *first == root / "latest" && fs::is_directory(*first) && fs::is_empty(*first),
            "a first view run gets an empty latest/");
    if (first) {
        touch(*first / "01-a.png");
    }
    auto second = start_view_run_directory(root);
    c.check(second && fs::is_empty(root / "latest") && fs::exists(root / "previous" / "01-a.png"),
            "the next run moves latest/ to previous/");
    if (second) {
        touch(*second / "01-b.png");
    }
    auto third = start_view_run_directory(root);
    c.check(third && fs::exists(root / "previous" / "01-b.png") && !fs::exists(root / "previous" / "01-a.png"),
            "previous/ holds only the run before (older images deleted)");
    // No latest/ to replace it (a rotation that failed after the rename): previous/ is kept, not deleted early.
    fs::remove_all(root / "latest", ignored);
    auto recovered = start_view_run_directory(root);
    c.check(recovered && fs::exists(root / "previous" / "01-b.png") && fs::is_empty(root / "latest"),
            "a previous/ with no latest/ to replace it is kept");
    // An atomic writer's leftover temp in latest/ (a save interrupted before its rename): it rotates into
    // previous/ like a shot and is cleaned up with it, instead of refusing every run after. A look-alike refuses.
    touch(root / "latest" / "01-b.png.0123456789abcdef.tmp");
    auto with_temp = start_view_run_directory(root);
    c.check(with_temp && fs::exists(root / "previous" / "01-b.png.0123456789abcdef.tmp"),
            "a leftover atomic temp rotates into previous/ like a shot");
    auto cleaned_temp = start_view_run_directory(root);
    c.check(cleaned_temp && !fs::exists(root / "previous" / "01-b.png.0123456789abcdef.tmp"),
            "a leftover atomic temp is cleaned up with previous/");
    touch(root / "previous" / "01-b.png.bad.tmp");
    auto bogus_temp = start_view_run_directory(root);
    c.check(!bogus_temp && fs::exists(root / "previous" / "01-b.png.bad.tmp"),
            "a look-alike temporary name still refuses the run");
    fs::remove(root / "previous" / "01-b.png.bad.tmp", ignored);
    touch(root / "previous" / "01-b.png"); // the state the foreign-entry checks below expect
    for (const std::string_view foreign : {"notes.txt", "photo.png"}) {
        touch(root / "previous" / foreign);
        auto refused = start_view_run_directory(root);
        c.check(!refused && fs::exists(root / "previous" / foreign) && fs::exists(root / "previous" / "01-b.png"),
                std::format("a previous/ also holding '{}' is left alone, its screenshots too, and the run refused",
                            foreign));
        fs::remove(root / "previous" / foreign, ignored);
    }
    fs::remove_all(root / "previous", ignored);
    touch(root / "previous");
    auto not_directory = start_view_run_directory(root);
    c.check(!not_directory && fs::is_regular_file(root / "previous"),
            "a file named previous is left alone and the run refused");
    fs::remove(root / "previous", ignored);
    // A link's target might hold anything. Creating links needs a privilege on Windows: checked where it works.
    const fs::path elsewhere = root / "elsewhere";
    fs::create_directories(elsewhere, ignored);
    touch(elsewhere / "01-x.png");
    std::error_code linked;
    fs::create_directory_symlink(elsewhere, root / "previous", linked);
    if (!linked) {
        auto through_link = start_view_run_directory(root);
        c.check(!through_link && fs::exists(elsewhere / "01-x.png"),
                "a previous/ that is a link is refused, its target untouched");
        fs::remove(root / "previous", ignored);
        std::error_code level_linked;
        fs::create_directory_symlink(elsewhere, root / "linked-level", level_linked);
        if (!level_linked) {
            auto through_level_link = start_view_run_directory(root / "linked-level");
            c.check(!through_level_link && fs::exists(elsewhere / "01-x.png") && !fs::exists(elsewhere / "latest"),
                    "a level directory that is a link is refused, its target untouched");
        }
    }

    const fs::path manual = root / "manual";
    fs::create_directories(manual);
    for (int i = 0; i < 5; ++i) {
        touch(manual / std::format("2026121{}-000000-000.png", i));
    }
    touch(manual / "keep.txt");
    touch(manual / "00000000-photo.png");
    touch(manual / "20261212-000000-000.png.0123456789abcdef.tmp");
    prune_shots(manual, 3);
    c.check(!fs::exists(manual / "20261210-000000-000.png") && !fs::exists(manual / "20261211-000000-000.png") &&
                fs::exists(manual / "20261212-000000-000.png") && fs::exists(manual / "20261214-000000-000.png") &&
                fs::exists(manual / "keep.txt") && fs::exists(manual / "00000000-photo.png") &&
                fs::exists(manual / "20261212-000000-000.png.0123456789abcdef.tmp"),
            "prune_shots keeps the newest F12 shots and touches nothing else (a manual temp may be another session's)");
    // A manual/ that is a link: pruning it would delete in its target. Checked where links can be created.
    const fs::path manual_elsewhere = root / "manual-elsewhere";
    fs::create_directories(manual_elsewhere, ignored);
    touch(manual_elsewhere / "20261210-000000-000.png");
    std::error_code manual_linked;
    fs::create_directory_symlink(manual_elsewhere, root / "manual-link", manual_linked);
    if (!manual_linked) {
        prune_shots(root / "manual-link", 0);
        c.check(fs::exists(manual_elsewhere / "20261210-000000-000.png") && is_link(root / "manual-link") &&
                    !is_link(manual_elsewhere) && !is_link(root / "does-not-exist"),
                "prune_shots through a linked manual/ deletes nothing; is_link sees the link itself");
    }
    // Leftover one-shot temporaries: recognized shot.png temps go, look-alikes and shot.png itself stay.
    touch(root / "shot.png.0123456789abcdef.tmp");
    touch(root / "shot.png.bad.tmp");
    touch(root / "shot.png");
    remove_one_shot_temporaries(root);
    c.check(!fs::exists(root / "shot.png.0123456789abcdef.tmp") && fs::exists(root / "shot.png.bad.tmp") &&
                fs::exists(root / "shot.png"),
            "one-shot temporaries are cleaned up, look-alikes and shot.png left alone");
    c.check(view_shot_name(4, "spinner ramp") == "05-spinner_ramp.png" &&
                view_shot_name(0, "../a/b:c.d") == "01-___a_b_c_d.png" &&
                view_shot_name(0, std::string(300, 'v')) == "01-" + std::string(kMaxShotNameChars, 'v') + ".png",
            "view shots are numbered, their names kept to short plain file names");
    c.check(is_view_shot_name(view_shot_name(63, std::string(300, 'v'))) && is_view_shot_name("01-a.png") &&
                !is_view_shot_name("photo.png") && !is_view_shot_name("01-.png") && !is_view_shot_name("01-a b.png"),
            "view shot names are recognised, others not");
    c.check(shot_directory_name("benchmark") == "benchmark" && shot_directory_name("..") == "__" &&
                shot_directory_name("") == "level",
            "level directory names are plain (never . or ..)");
    const auto time = std::chrono::sys_days{std::chrono::year{2026} / 12 / 15} + std::chrono::hours{10} +
                      std::chrono::minutes{15} + std::chrono::seconds{30} + std::chrono::milliseconds{7};
    c.check(manual_shot_name(time) == "20261215-101530-007.png" && is_manual_shot_name(manual_shot_name(time)) &&
                !is_manual_shot_name("20261215-101530-007.jpg") && !is_manual_shot_name("2026121x-101530-007.png"),
            "manual shot names are UTC times to the ms, and recognised");
    fs::remove_all(root, ignored);
}

} // namespace

void shots_tests(Checker& c)
{
    test_benchmark(c);
    test_benchmark_capture(c);
    test_shots(c);
}

} // namespace taw::tests
