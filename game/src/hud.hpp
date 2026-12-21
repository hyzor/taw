#pragma once

// The in-game HUD (PLAN 10.3c): while running, a small top-left panel with the course name, the clock, for a few
// seconds after a checkpoint the split against the ghost (10.8b), and the falls (only once there are any, on a course
// with checkpoints); on finish, a card in the middle of the screen with "Finish!", "New record!" and what it gained
// under it when it is one, the time with the previous best (and, unless a record, its split) beside it, the falls (with checkpoints), and
// the keys to go on. Built with Kiln's own UI overlay. Hidden in benchmark and screenshot runs and
// toggled with H (clean F12 shots). The title bar keeps its own run text, falls included, for windowed play and logs.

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

// The font file copied next to the executable: Fira Sans Regular, SIL Open Font License 1.1 (game/assets/fonts).
inline constexpr std::string_view kHudFontFile = "FiraSans-Regular.ttf";

// The run's clock in seconds, without the unit (the HUD draws "s" itself, closer than a space): "12.3" while running
// (tenths rounded down, as the title bar), "41.23" once finished. Written into `buffer` (truncated if it doesn't fit;
// no heap).
[[nodiscard]] std::string_view format_hud_time(std::span<char> buffer, const Run& run);

// "No falls", "1 fall" or "3 falls". Written into `buffer` (truncated if it doesn't fit; no heap).
[[nodiscard]] std::string_view format_hud_falls(std::span<char> buffer, std::uint32_t falls);

// The finish card's record line: "New record!", then what beat the previous best -- the time gained to the
// millisecond ("New record! -0.004 s": the card's hundredths can show two ticks apart as equal), or at the same time
// the falls saved ("New record! 1 fall fewer"). Plain ASCII (the card's Medium size has no other glyphs). Written into
// `buffer` (truncated if it doesn't fit; no heap).
[[nodiscard]] std::string_view format_record_gain(std::span<char> buffer, double seconds, std::uint32_t falls,
                                                  std::optional<double> previous_seconds,
                                                  std::uint32_t previous_falls);

// A split (PLAN 10.8b): `seconds` against `reference`, in hundredths, each rounded to the hundredth first, so a split
// matches the times as the HUD shows them (the finish card's time and best never read one apart from their split).
// Negative: ahead of the reference. None when either time is too long (or not finite) to show as hundredths (a
// saved best near 1e19 s parses): no split rather than an overflowing one.
[[nodiscard]] std::optional<std::int64_t> split_hundredths(double seconds, double reference) noexcept;

// A split as the HUD writes it: "-1.23 s" ahead, "+0.45 s" behind, "±0.00 s" even (ASCII signs and Latin-1's '±':
// the HUD's Normal size has no U+2212). Written into `buffer` (truncated if it doesn't fit; no heap).
[[nodiscard]] std::string_view format_split(std::span<char> buffer, std::int64_t hundredths);

// A split's colour: ahead in the record's green, behind in red, even in the quiet status grey.
[[nodiscard]] glm::vec4 split_color(std::int64_t hundredths) noexcept;

// A medal's text colour, on the finish card and in the course menu.
[[nodiscard]] glm::vec4 medal_color(Medal medal) noexcept;

// How long a checkpoint's split stays in the top-left panel.
inline constexpr double kSplitShowSeconds = 4.0;

// What the finish card shows besides the run: whether Enter loads a next course, the course's best as it was before
// this finish (none outside the shipped courses or on a first finish) and whether this finish beat it.
// (Whether falls count is draw_hud()'s `counts_falls`.)
struct HudFinish {
    bool enter_next = false;
    std::optional<double> previous_best;
    std::uint32_t previous_falls = 0; // the previous best's falls (a same-time record saved some)
    bool new_best = false;
    // The marble's dynamics were tuned in the debug panel during the run: nothing was saved (G-108).
    bool tuned = false;
    // The course's medal times (PLAN 10.5): the card shows the medal this run earned and the next one's time. None: no
    // medals here, or a run that isn't saved.
    std::optional<MedalTimes> medals;
};

// Draws the HUD in `ui`'s units: the top-left panel while the run is ready or running, the finish card once it is
// finished. Call after ui.begin_frame(). `counts_falls` is false on a course without checkpoints: a fall there goes
// back to the start, so neither the panel nor the card shows falls. `split` (split_hundredths()) is drawn under the
// panel's clock while running; the card shows its own split against `finish.previous_best`, except on a record
// (`finish.new_best`: the record line already gives the gain).
void draw_hud(kiln::Ui& ui, std::string_view course_name, const Run& run, bool counts_falls = true,
              const HudFinish& finish = {}, std::optional<std::int64_t> split = std::nullopt);

} // namespace taw
