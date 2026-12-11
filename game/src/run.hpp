#pragma once

// One attempt at a level (PLAN Step 9.2, HANDBOOK G-015): its clock and falls. The clock starts on the first push, so
// time spent looking around at the start doesn't count, and stops when the marble reaches the goal. Falling off
// respawns the marble and counts a fall; the clock keeps running. Pure data, driven by TawGame once per tick.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace taw {

enum class RunState : std::uint8_t {
    Ready,    // at the start, the clock at 0
    Running,  // pushed at least once
    Finished, // reached the goal; the clock is stopped
};

class Run {
public:
    // A push was given this tick: the clock starts if it hasn't.
    void pushed() noexcept;
    // Advances the clock by one tick of `dt` seconds while running.
    void tick(double dt) noexcept;
    // The marble fell off (counted unless the run is over).
    void fell() noexcept;
    // The marble reached the goal: the clock stops. Returns true the first time.
    bool finish() noexcept;
    // Back to Ready: clock and falls at 0.
    void restart() noexcept { *this = Run{}; }

    [[nodiscard]] RunState state() const noexcept { return state_; }
    [[nodiscard]] double seconds() const noexcept { return seconds_; }
    [[nodiscard]] std::uint32_t falls() const noexcept { return falls_; }

private:
    RunState state_ = RunState::Ready;
    double seconds_ = 0.0;
    std::uint32_t falls_ = 0;
};

// Level names longer than this (in bytes) are cut short in the title, so the run's status always fits in 128 bytes.
inline constexpr std::size_t kMaxTitleNameLength = 48;

// The run as one line for the title bar, e.g. "Taw · First steps · 12.3 s · 2 falls", written into `buffer`
// (truncated if it doesn't fit; no heap allocation). Returns the written part.
[[nodiscard]] std::string_view format_run_title(std::span<char> buffer, std::string_view level_name, const Run& run);

} // namespace taw
