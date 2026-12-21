#pragma once

// The course menu (PLAN 10.3d): a centred panel over the paused game, driven by up/down/Enter/Esc. Entries are
// Resume, the courses (the current one marked), Restart course and Quit, in that order. Drawn with Kiln's own UI
// (the widgets the menus need: a panel, labels and a vertical list with a selected row).

#include "medals.hpp"
#include "progress.hpp"

#include <kiln/ui/ui.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace taw {

// A shipped course as the menu lists it: its name, and whether falls count there (only with checkpoints; without,
// a fall goes back to the start, so the best is shown as a time alone).
struct MenuCourse {
    std::string name;
    bool counts_falls = true;
    std::optional<std::uint8_t> difficulty; // its 1-5 rating (PLAN 10.10), if rated
    std::optional<MedalTimes> medals;       // its medal times (PLAN 10.5), if any
};

class CourseMenu {
public:
    enum class Kind : std::uint8_t { Resume, Course, Restart, Ghost, Quit };
    struct Choice {
        Kind kind = Kind::Resume;
        std::size_t course = 0; // when kind is Course
    };

    [[nodiscard]] bool open() const noexcept { return open_; }
    void open_menu() noexcept
    {
        open_ = true;
        error_.clear();
    }
    void close() noexcept { open_ = false; }
    // Opens without clearing a stored error (a failed load that started outside the menu, e.g. Enter on finish).
    void open_keep_error() noexcept { open_ = true; }
    void toggle() noexcept
    {
        open_ = !open_;
        if (open_) {
            error_.clear();
        }
    }

    [[nodiscard]] static constexpr std::size_t entry_count(std::size_t courses) noexcept { return courses + 4; }

    [[nodiscard]] std::size_t selected() const noexcept { return selected_; }
    // Moves the selection by `delta` entries (wrapping), skipping locked courses: they are unselectable.
    void move(int delta, std::size_t courses, const Progress& progress) noexcept;

    // What the selected entry does.
    [[nodiscard]] Choice activate(std::size_t courses) const noexcept;

    // A load failure's message, shown under the list until the menu closes.
    void set_error(std::string error) { error_ = std::move(error); }
    void clear_error() noexcept { error_.clear(); }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    // Draws the centred panel in `ui`'s units. `course_list` is kCourses in order; `current` is the course being
    // played, if any (marked); `progress` greys locked courses and shows each best (PLAN 10.3e); `ghost_on` is the
    // ghost setting's entry.
    void draw(kiln::Ui& ui, std::span<const MenuCourse> course_list, std::optional<std::size_t> current,
              const Progress& progress, bool ghost_on) const;

private:
    bool open_ = false;
    std::size_t selected_ = 0;
    std::string error_;
};

} // namespace taw
