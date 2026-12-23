#pragma once

// The main loop: fixed-rate simulation ticks, variable-rate rendering.
//
// Elapsed real time is added to an accumulator and consumed in fixed ticks, which keep their own schedule
// independent of the frame rate. OS events are pumped right before every tick, so input reaches the
// simulation as early as possible and every key press is seen by exactly one tick. Rendering receives an interpolation factor
// (alpha) between the previous and current tick so motion is smooth at any frame rate.
//
// The game is any type with tick() and render() members (see the Game concept): no virtual calls. render() may
// return bool, false when it drew nothing (e.g. the swapchain was being recreated); only drawn frames count as
// steady-state frames for the heap allocation summary. A game may also have frame_ready() (bool): when a frame is
// due but frame_ready() says it can't start without blocking (a FIFO swapchain with no free image, PLAN 10.2l), the
// loop doesn't render, keeps ticking and reading input on schedule, and asks again after a short poll. A tick or render that does deliberate one-off work (writing
// a file, printing a report) calls LoopControl::mark_one_off(): that iteration's allocations are reported as
// one-off, not steady state, so the zero-allocation check stays about the per-frame work.

#include "kiln/core/alloc_tracker.hpp"
#include "kiln/core/frame_arena.hpp"
#include "kiln/core/frame_stats.hpp"
#include "kiln/platform/events.hpp"
#include "kiln/platform/gamepad.hpp"
#include "kiln/platform/keyboard.hpp"
#include "kiln/platform/window.hpp"

#include <algorithm>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <thread>
#include <utility>

namespace kiln {

struct LoopConfig {
    std::uint32_t tick_rate = 240;           // simulation ticks per second
    std::uint32_t max_frame_rate = 0;        // 0 = uncapped (pacing left to presentation)
    std::uint32_t max_ticks_per_frame = 24;  // beyond this (100 ms at 240 Hz), time is dropped
    std::optional<std::chrono::duration<double>> run_for;  // quit automatically after this long
    // Heap allocations after this long count as steady state (caches, pools and log buffers have grown by then).
    std::chrono::duration<double> warmup{1.0};
    std::size_t frame_arena_bytes = std::size_t{1} << 20; // per-frame scratch memory (FrameContext::arena)
};

class LoopControl {
public:
    void request_quit() noexcept { quit_requested_ = true; }
    [[nodiscard]] bool quit_requested() const noexcept { return quit_requested_; }
    // This loop iteration did one-off work (a screenshot write, a report): count its allocations apart.
    void mark_one_off() noexcept { one_off_ = true; }
    [[nodiscard]] bool take_one_off() noexcept { return std::exchange(one_off_, false); }

private:
    bool quit_requested_ = false;
    bool one_off_ = false;
};

struct TickContext {
    const Keyboard& keyboard;
    double dt = 0.0;        // seconds per tick (constant)
    std::uint64_t tick = 0; // index of this tick since start
    LoopControl& control;
    const Gamepad* gamepad = nullptr; // none: the loop runs without controllers
};

struct FrameContext {
    float alpha;         // 0..1: how far real time is between the last tick and the next one
    double frame_dt;     // seconds since the previous frame
    std::uint64_t frame; // index of this frame since start
    Window& window;
    FrameStats& stats;   // for reporting extra measurements (e.g. GPU time)
    FrameArena& arena;   // scratch memory for this frame only, reset before every render() call
    LoopControl& control;
};

template <class G>
concept Game = requires(G& game, const TickContext& tick, const FrameContext& frame) {
    game.tick(tick);
    game.render(frame);
};

// Without a frame_ready(), every due frame is rendered (render() may then block in presentation).
template <class G>
[[nodiscard]] bool game_frame_ready(G& game)
{
    if constexpr (requires { { game.frame_ready() } -> std::convertible_to<bool>; }) {
        return game.frame_ready();
    } else {
        return true;
    }
}

// `gamepad` may be null: no controllers.
template <Game G>
void run_game_loop(Window& window, Keyboard& keyboard, Gamepad* gamepad, G& game, const LoopConfig& config)
{
    using Clock = std::chrono::steady_clock;
    using std::chrono::nanoseconds;

    const nanoseconds tick_dt{std::chrono::seconds{1}};
    const nanoseconds tick_step = tick_dt / config.tick_rate;
    const nanoseconds max_accumulated = tick_step * config.max_ticks_per_frame;
    const nanoseconds frame_period =
        config.max_frame_rate > 0 ? nanoseconds{std::chrono::seconds{1}} / config.max_frame_rate : nanoseconds{0};
    const double tick_seconds = std::chrono::duration<double>{tick_step}.count();
    // How soon a frame that wasn't ready is asked about again: well under a frame, so the image a vblank frees is
    // used promptly, without spinning.
    constexpr nanoseconds kReadyPoll = std::chrono::milliseconds{1};

    LoopControl control;
    FrameStats stats;
    FrameArena arena{config.frame_arena_bytes};
    std::uint64_t tick = 0;
    std::uint64_t frame = 0;
    nanoseconds accumulator{0};
    nanoseconds busy{0}; // CPU time spent since the last rendered frame, excluding sleeps

    const Clock::time_point start = Clock::now();
    Clock::time_point previous_iteration = start;
    Clock::time_point previous_render = start;
    Clock::time_point next_render = start;

    // Each iteration runs the ticks that are due, renders if a frame is due, then sleeps until the next tick
    // or frame deadline, whichever comes first. Ticks keep their own schedule, so a low frame cap neither
    // slows the simulation nor delays input; the accumulator clamp only absorbs real stalls.
    while (!control.quit_requested() && !window.close_requested()) {
        const Clock::time_point iteration_start = Clock::now();
        const std::uint64_t allocations_before = heap_allocation_count();
        // Classified by when the iteration started, so a warm-up iteration that ends after the boundary stays warm-up.
        const bool steady = iteration_start - start >= config.warmup;
        accumulator += iteration_start - previous_iteration;
        previous_iteration = iteration_start;
        if (accumulator > max_accumulated) {
            stats.record_dropped_time(accumulator - max_accumulated);
            accumulator = max_accumulated;
        }

        while (accumulator >= tick_step && !control.quit_requested()) {
            pump_events(window, keyboard, gamepad);
            stats.record_input_read(Clock::now());
            game.tick(TickContext{.keyboard = keyboard, .dt = tick_seconds, .tick = tick, .control = control,
                                  .gamepad = gamepad});
            accumulator -= tick_step;
            ++tick;
            stats.record_ticks(1);
        }

        const bool capped = frame_period.count() > 0;
        const bool due = !window.minimized() && (!capped || iteration_start >= next_render);
        // A due frame that can't start yet stays due (next_render unchanged) and is asked about again after the poll.
        const bool ready = !due || game_frame_ready(game);
        // A tick that requested quit (e.g. a failed course switch that tore the course down) draws no more frames:
        // rendering it would read state the tick already invalidated.
        const bool render = due && ready && !control.quit_requested();
        nanoseconds frame_interval{0};
        bool drawn = false;
        if (render) {
            frame_interval = iteration_start - previous_render;
            previous_render = iteration_start;
            if (capped) {
                next_render += frame_period;
                if (next_render <= iteration_start) { // fell behind: don't render a burst to catch up
                    next_render = iteration_start + frame_period;
                }
            }

            const auto alpha = static_cast<float>(static_cast<double>(accumulator.count()) /
                                                   static_cast<double>(tick_step.count()));
            arena.reset();
            const FrameContext frame_context{.alpha = std::clamp(alpha, 0.0f, 1.0f),
                                             .frame_dt = std::chrono::duration<double>{frame_interval}.count(),
                                             .frame = frame,
                                             .window = window,
                                             .stats = stats,
                                             .arena = arena,
                                             .control = control};
            if constexpr (std::is_same_v<decltype(game.render(frame_context)), bool>) {
                drawn = game.render(frame_context);
            } else {
                game.render(frame_context);
                drawn = true;
            }
            ++frame;
        }

        const Clock::time_point work_end = Clock::now();
        busy += work_end - iteration_start;
        if (render) {
            stats.record_frame(frame_interval, busy);
            busy = nanoseconds{0};
            if (steady && drawn) {
                stats.record_steady_frame();
            }
        }
        // The iteration's allocations go into the interval that is about to be reported; the report's own
        // allocations (if any) count towards the next one.
        const std::uint64_t allocations_after_work = heap_allocation_count();
        // Taken every iteration, so a mark made during warm-up doesn't carry over to the first steady one.
        const bool one_off = control.take_one_off();
        AllocationPhase phase = AllocationPhase::WarmUp;
        if (steady) {
            phase = one_off ? AllocationPhase::OneOff : AllocationPhase::Steady;
        }
        stats.record_allocations(allocations_after_work - allocations_before, phase);
        stats.log_if_due(work_end);
        stats.record_allocations(heap_allocation_count() - allocations_after_work,
                                 steady ? AllocationPhase::Steady : AllocationPhase::WarmUp);

        if (config.run_for && work_end - start >= *config.run_for) {
            break;
        }

        // Uncapped, visible and not waiting for a frame: go straight to the next frame. Otherwise sleep until the
        // next tick, frame deadline or readiness poll, whichever comes first.
        if (!window.minimized() && !capped && ready) {
            continue;
        }
        Clock::time_point wake = iteration_start + (tick_step - accumulator);
        if (!ready) {
            wake = std::min(wake, work_end + kReadyPoll);
        } else if (!window.minimized()) {
            wake = std::min(wake, next_render);
        }
        std::this_thread::sleep_until(wake);
    }
    stats.log_summary();
}

} // namespace kiln
