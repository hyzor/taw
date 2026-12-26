#pragma once

// The in-game HUD (PLAN 10.3c, 11.1): while running, a small top-left panel with the course name, the clock and the best
// run's split times, with how far ahead or behind them this run is (10.8b), and "Checkpoint missed" at the top while one
// is (17.1); on finish, a card in the middle of the
// screen: "Course complete!", the medal earned, the time, "New record!" with what it gained or else the split against
// the best, the next medal's time beside its disc, and the keys to go on. Falls count (they break a tie in time) but
// are shown nowhere in the game's UI (user, 2026-12-22); the title bar and the log keep them. Built with Kiln's own UI
// overlay. Hidden in benchmark and screenshot runs and toggled with H (clean F12 shots).

#include "level.hpp"
#include "medals.hpp"
#include "run.hpp"

#include <glm/vec4.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace kiln {
class Ui;
}

namespace taw {

// The font files copied next to the executable: Fira Sans, SIL Open Font License 1.1 (game/assets/fonts). Regular for
// text, SemiBold for titles and the clock.
inline constexpr std::string_view kHudFontFile = "FiraSans-Regular.ttf";
inline constexpr std::string_view kHudHeadingFontFile = "FiraSans-SemiBold.ttf";

// The run's clock in seconds, without the unit (the HUD draws "s" itself, closer than a space): "12.3" while running
// (tenths rounded down, as the title bar), "41.23" once finished. Written into `buffer` (truncated if it doesn't fit;
// no heap).
[[nodiscard]] std::string_view format_hud_time(std::span<char> buffer, const Run& run);

// The finish card's record line: "New record!", then the time gained on the previous best, to the millisecond ("New
// record! -0.004 s": the card's hundredths can show two ticks apart as equal). Alone on a first finish, and on a record
// at the same time (fewer falls). Plain ASCII (the card's Medium size has no other glyphs). Written into `buffer`
// (truncated if it doesn't fit; no heap).
[[nodiscard]] std::string_view format_record_gain(std::span<char> buffer, double seconds,
                                                  std::optional<double> previous_seconds);

// A split (PLAN 10.8b): `seconds` against `reference`, in hundredths, each rounded to the hundredth first, so a split
// matches the times as the HUD shows them (the finish card's time and best never read one apart from their split).
// Negative: ahead of the reference. None when either time is too long (or not finite) to show as hundredths (a
// saved best near 1e19 s parses): no split rather than an overflowing one.
[[nodiscard]] std::optional<std::int64_t> split_hundredths(double seconds, double reference) noexcept;

// A split as the HUD writes it: "-1.23 s" ahead, "+0.45 s" behind, "0.00 s" even (ASCII only: the
// finish card's Medium size has no other glyphs). Written into `buffer` (truncated if it doesn't fit; no heap).
[[nodiscard]] std::string_view format_split(std::span<char> buffer, std::int64_t hundredths);

// A split's colour: ahead in the record's green, behind in red, even in the quiet status grey.
[[nodiscard]] glm::vec4 split_color(std::int64_t hundredths) noexcept;

// A medal's text colour, on the finish card and in the course menu.
[[nodiscard]] glm::vec4 medal_color(Medal medal) noexcept;

// One line to cross, a checkpoint or the finish, as the top-left panel lists it for the whole run.
struct HudSplit {
    bool taken = false;         // a checkpoint taken this run: its flag is green
    std::optional<double> best; // the best run's time there: the time to beat
    std::optional<double> run;  // this run's, once it crossed the line
};

// The finish card's entrance (PLAN 11.2): the card fades in while it rises into place, then the medal falls onto it, from
// nearer the eye, and gives a small bounce. Only a look: the keys work from the first frame.
inline constexpr double kFinishMotionSeconds = 0.75;
struct FinishMotion {
    float card_opacity = 1.0f;
    float card_drop = 0.0f; // units below its place
    float medal_opacity = 1.0f;
    float medal_lift = 0.0f; // units above its place
    float medal_scale = 1.0f;
};
// `seconds` after the finish; settled from kFinishMotionSeconds on.
[[nodiscard]] FinishMotion finish_motion(double seconds) noexcept;

// What the finish card shows besides the run: whether there is a next course to load, the course's best as it was before
// this finish (none outside the shipped courses or on a first finish) and whether this finish beat it.
struct HudFinish {
    bool enter_next = false;
    std::optional<double> previous_best;
    bool new_best = false;
    // The marble's dynamics were tuned in the debug panel during the run: nothing was saved (G-108).
    bool tuned = false;
    // The course's medal times (PLAN 10.5): the card shows the medal this run earned and the next one's time. None: no
    // medals here, or a run that isn't saved.
    std::optional<MedalTimes> medals;
    // Since the finish, for finish_motion(); by default the card has settled.
    double seconds = kFinishMotionSeconds;
    InputHints keys; // what the hints name
};

// Draws the HUD in `ui`'s units: the top-left panel (and the missed checkpoint's notice) while the run is ready or running, the finish card once it is
// finished. Call after ui.begin_frame(). `splits` are the course's checkpoints in
// order, then the finish: under the panel's clock, each shows the time to beat until crossed, then the split against it.
// A checkpoint is always listed, red until taken, numbered if there are several, and one missed or skipped says so; a finish
// without a best is left out. The card shows its own split against `finish.previous_best`, except on a record
// (`finish.new_best`: the record line already gives the gain).
void draw_hud(kiln::Ui& ui, std::string_view course_name, const Run& run,
              const HudFinish& finish = {}, std::span<const HudSplit> splits = {});

// What the player has done of what the tutorial teaches (PLAN 17.4).
struct LessonsDone {
    bool rolled = false;
    bool turned = false; // the camera
    bool recentred = false;
    bool jumped = false;
};

// The tutorial's HUD, instead of draw_hud(): what `teaches` names, a line for each control, green once done. Where a
// checkpoint's notice goes.
void draw_prompt(kiln::Ui& ui, Prompt::Lesson teaches, const LessonsDone& done, const InputHints& keys);
// And after its finish: a small card with the keys to go on. No time, as there is no clock.
void draw_tutorial_finish(kiln::Ui& ui, const InputHints& keys);

} // namespace taw
