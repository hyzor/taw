#pragma once

// The main loop: fixed-rate simulation ticks, variable-rate rendering.
//
// Each frame, the elapsed real time is added to an accumulator and consumed in fixed ticks.
// OS events are pumped right before every tick, so input reaches the simulation as early as possible
// and every key press is seen by exactly one tick. Rendering receives an interpolation factor
// (alpha) between the previous and current tick so motion is smooth at any frame rate.
//
// The game is any type with tick() and render() members (see the Game concept): no virtual calls.

#include "kiln/core/frame_stats.hpp"
#include "kiln/platform/events.hpp"
#include "kiln/platform/keyboard.hpp"
#include "kiln/platform/window.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <thread>

namespace kiln {

struct LoopConfig {
    std::uint32_t tick_rate = 240;           // simulation ticks per second
    std::uint32_t max_frame_rate = 0;        // 0 = uncapped (pacing left to presentation)
    std::uint32_t max_ticks_per_frame = 24;  // beyond this (100 ms at 240 Hz), time is dropped
    std::optional<std::chrono::duration<double>> run_for;  // quit automatically after this long
};

class LoopControl {
public:
    void request_quit() noexcept { quit_requested_ = true; }
    [[nodiscard]] bool quit_requested() const noexcept { return quit_requested_; }

private:
    bool quit_requested_ = false;
};

struct TickContext {
    const Keyboard& keyboard;
    double dt;           // seconds per tick (constant)
    std::uint64_t tick;  // index of this tick since start
    LoopControl& control;
};

struct FrameContext {
    float alpha;         // 0..1: how far real time is between the last tick and the next one
    double frame_dt;     // seconds since the previous frame
    std::uint64_t frame; // index of this frame since start
    Window& window;
};

template <class G>
concept Game = requires(G& game, const TickContext& tick, const FrameContext& frame) {
    game.tick(tick);
    game.render(frame);
};

template <Game G>
void run_game_loop(Window& window, Keyboard& keyboard, G& game, const LoopConfig& config)
{
    using Clock = std::chrono::steady_clock;
    using std::chrono::nanoseconds;

    const nanoseconds tick_dt{std::chrono::seconds{1}};
    const nanoseconds tick_step = tick_dt / config.tick_rate;
    const nanoseconds max_accumulated = tick_step * config.max_ticks_per_frame;
    const nanoseconds frame_period =
        config.max_frame_rate > 0 ? nanoseconds{std::chrono::seconds{1}} / config.max_frame_rate : nanoseconds{0};
    const double tick_seconds = std::chrono::duration<double>{tick_step}.count();

    LoopControl control;
    FrameStats stats;
    std::uint64_t tick = 0;
    std::uint64_t frame = 0;
    nanoseconds accumulator{0};

    const Clock::time_point start = Clock::now();
    Clock::time_point previous_frame = start;

    while (!control.quit_requested() && !window.close_requested()) {
        const Clock::time_point frame_start = Clock::now();
        const nanoseconds frame_interval = frame_start - previous_frame;
        previous_frame = frame_start;

        accumulator += frame_interval;
        if (accumulator > max_accumulated) {
            stats.record_dropped_time(accumulator - max_accumulated);
            accumulator = max_accumulated;
        }

        std::uint32_t ticks_this_frame = 0;
        while (accumulator >= tick_step && !control.quit_requested()) {
            pump_events(window, keyboard);
            game.tick(TickContext{.keyboard = keyboard, .dt = tick_seconds, .tick = tick, .control = control});
            accumulator -= tick_step;
            ++tick;
            ++ticks_this_frame;
        }

        if (!window.minimized()) {
            const float alpha = static_cast<float>(static_cast<double>(accumulator.count()) /
                                                   static_cast<double>(tick_step.count()));
            game.render(FrameContext{.alpha = std::clamp(alpha, 0.0f, 1.0f),
                                     .frame_dt = std::chrono::duration<double>{frame_interval}.count(),
                                     .frame = frame,
                                     .window = window});
            ++frame;
        }

        const Clock::time_point work_end = Clock::now();
        stats.record_ticks(ticks_this_frame);
        stats.record_frame(frame_interval, work_end - frame_start);
        stats.log_if_due(work_end);

        if (config.run_for && work_end - start >= *config.run_for) {
            break;
        }

        // Pacing: while minimized, wake for the next tick only; otherwise honour the frame cap, if any.
        if (window.minimized()) {
            std::this_thread::sleep_until(frame_start + (tick_step - accumulator));
        } else if (frame_period.count() > 0) {
            std::this_thread::sleep_until(frame_start + frame_period);
        }
    }
}

} // namespace kiln
