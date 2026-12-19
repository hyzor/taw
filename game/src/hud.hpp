#pragma once

// The in-game HUD (PLAN 10.3c): a small top-left panel with the course name, time and falls, built with Kiln's own
// UI overlay. Hidden in benchmark and screenshot runs and toggled with H (clean F12 shots). The title bar keeps its
// own run text for windowed play and logs.

#include "progress.hpp"
#include "run.hpp"

#include <cstddef>
#include <span>
#include <string_view>

namespace kiln {
class Ui;
}

namespace taw {

// The font file copied next to the executable: Fira Sans Regular, SIL Open Font License 1.1 (game/assets/fonts).
inline constexpr std::string_view kHudFontFile = "FiraSans-Regular.ttf";

// The run's HUD status line: "12.3 s · 2 falls" while running (tenths rounded down, as the title bar), or on finish
// "Finished in 41.23 s · 1 fall · R to retry" (plus "· Enter: next course" when `enter_next`). Written into `buffer`
// (truncated if it doesn't fit; no heap).
[[nodiscard]] std::string_view format_hud_status(std::span<char> buffer, const Run& run, bool enter_next = false);

// The best line under the clock (PLAN 10.3e): "Best 41.23 s · 1 fall", plus "· New best" on the finish that set it.
// Written into `buffer` (truncated if it doesn't fit; no heap).
[[nodiscard]] std::string_view format_hud_best(std::span<char> buffer, const CourseProgress& best, bool new_best);

// Draws the HUD at the target's top-left in `ui`'s units. Call after ui.begin_frame() with the course name and run;
// `enter_next` adds the finish line's next-course hint (there is a next course to enter), `best` (when it has a best)
// adds its line under the clock, and `new_best` marks the finish that just set it.
void draw_hud(kiln::Ui& ui, std::string_view course_name, const Run& run, bool enter_next = false,
              const CourseProgress* best = nullptr, bool new_best = false);

} // namespace taw
