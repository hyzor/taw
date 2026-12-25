#pragma once

// One attempt at a level (PLAN Step 9.2, HANDBOOK G-015): its clock and falls. The clock starts on the first push, so
// time spent looking around at the start doesn't count, and stops when the marble reaches the goal. Falling off
// respawns the marble and counts a fall; the clock keeps running. The run also remembers the last checkpoint
// reached (PLAN 10.3a; a line since 10.8a), where a fall respawns. Pure data, driven by TawGame once per tick.

#include "course_line.hpp"

#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace taw {

enum class RunState : std::uint8_t {
    Ready,    // at the start, the clock at 0
    Running,  // pushed at least once
    Finished, // reached the goal; the clock is stopped
};

// What the on-screen hints call the controls: the keyboard's by default, else the controller's own button names (PLAN
// 14.4). Static text.
struct InputHints {
    std::string_view roll = "WASD or arrow keys";
    std::string_view restart = "R";
    std::string_view next = "Enter";
    std::string_view menu = "Esc";
    std::string_view back = "Esc"; // this and the rest in the menu
    std::string_view next_tab = "Tab";
    std::string_view remove = "Del";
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
    // The marble is on checkpoint `index` (course order): it becomes the respawn point if it is later than the current
    // one, so rolling back over an earlier pad doesn't move the respawn backwards. Returns true when it did. Ignored
    // once finished.
    bool reach_checkpoint(std::uint32_t index) noexcept;
    // Back to Ready: clock and falls at 0, no checkpoint.
    void restart() noexcept { *this = Run{}; }

    [[nodiscard]] RunState state() const noexcept { return state_; }
    [[nodiscard]] double seconds() const noexcept { return seconds_; }
    [[nodiscard]] std::uint32_t falls() const noexcept { return falls_; }
    // The last checkpoint reached; none: respawn at the start.
    [[nodiscard]] std::optional<std::uint32_t> checkpoint() const noexcept { return checkpoint_; }

private:
    RunState state_ = RunState::Ready;
    double seconds_ = 0.0;
    std::uint32_t falls_ = 0;
    std::optional<std::uint32_t> checkpoint_;
};

// Where a fall puts the marble back: the middle of the run's last checkpoint line (`checkpoints` in course order),
// else `start`.
[[nodiscard]] glm::vec3 respawn_point(const glm::vec3& start, std::span<const CourseLine> checkpoints,
                                      const Run& run) noexcept;

// Level names longer than this (in bytes) are cut short in the title, so the run's status always fits in 128 bytes.
inline constexpr std::size_t kMaxTitleNameLength = 48;

// The run as one line for the title bar, e.g. "Taw · First steps · 12.3 s · 2 falls", written into `buffer`
// (truncated if it doesn't fit; no heap allocation). Returns the written part.
[[nodiscard]] std::string_view format_run_title(std::span<char> buffer, std::string_view level_name, const Run& run,
                                                const InputHints& keys = {});

} // namespace taw
