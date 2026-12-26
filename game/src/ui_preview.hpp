#pragma once

// The game's UI with sample data, for looking at it (PLAN 11.1): `--screenshot --ui
// hud|hud-missed|tutorial|tutorial-finish|finish|finish-creator|finish-slow|finish-pad|menu|menu-courses|menu-tutorial|menu-locked|menu-random|menu-saved|menu-marbles|menu-marbles-locked|menu-controls|menu-controls-pad|menu-settings` draws one piece over the view, the same every time and without playing a
// course to get there. View runs only (a benchmark measures its cost).

#include "medals.hpp"
#include "menu.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace kiln {
class Ui;
}

namespace taw {

enum class UiPreview : std::uint8_t { Hud, HudMissed, Tutorial, TutorialFinish, Finish, FinishCreator, FinishSlow, FinishPad, Menu, MenuCourses, MenuTutorial, MenuLocked, MenuRandom, MenuSaved, MenuMarbles, MenuMarblesLocked, MenuControls, MenuControlsPad, MenuSettings };

// "hud", "hud-missed" (a checkpoint was missed), "tutorial" (its camera stage) and "tutorial-finish", "finish" (a record and a medal), "finish-creator" (the hidden medal), "finish-slow" (behind the best, no medal),
// "finish-pad" (the hints on a PlayStation controller) "menu" or one of its screens; none for anything else.
[[nodiscard]] std::optional<UiPreview> parse_ui_preview(std::string_view name) noexcept;

// Draws `preview` in `ui` (after its begin_frame()). `courses` are the menu's.
void draw_ui_preview(kiln::Ui& ui, UiPreview preview, std::string_view course_name,
                     std::span<const MenuCourse> courses);

} // namespace taw
