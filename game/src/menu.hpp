#pragma once

// The course menu (PLAN 10.3d): a centred panel over the paused game, driven by up/down/Enter/Esc or the mouse (11.3).
// Entries are Resume, the courses (the current one marked), a random course and the saved ones (PLAN Step 15; left and
// right choose the difficulty and the course), saving the one being played, Restart, the marble's look, the ghost's and
// the rumble's toggles and Quit, in that order. Drawn
// with Kiln's own UI, the game dimmed behind it, under the game's name in wood. Falls aren't shown here (user,
// 2026-12-22).

#include "medals.hpp"
#include "progress.hpp"

#include <kiln/ui/ui.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace taw {

// A shipped course as the menu lists it: its name, its difficulty as dots, and (from Progress) its best time and medal.
struct MenuCourse {
    std::string name;
    std::optional<std::uint8_t> difficulty; // its 1-5 rating (PLAN 10.10), if rated
    std::optional<MedalTimes> medals;       // its medal times (PLAN 10.5), if any
};

// What the entries for generated courses show, kept up to date by the game.
struct MenuGenerated {
    std::uint8_t difficulty = 2;       // of the next random course
    std::vector<std::string> saved;    // the saved courses' names
    std::size_t saved_index = 0;       // the one chosen, when there are any
    enum class Save : std::uint8_t { Nothing, Possible, Done } save = Save::Nothing; // of the course being played
};

class CourseMenu {
public:
    enum class Kind : std::uint8_t { Resume, Course, Random, Saved, Save, Restart, Marble, Ghost, Rumble, Quit };
    static constexpr std::size_t kAfterCourses = 8; // the entries below the courses, in Kind's order
    struct Choice {
        Kind kind = Kind::Resume;
        std::size_t course = 0; // when kind is Course
    };

    [[nodiscard]] bool open() const noexcept { return open_; }
    void open_menu() noexcept
    {
        open_ = true;
        rows_drawn_ = 0;
        error_.clear();
    }
    void close() noexcept { open_ = false; }
    // Opens without clearing a stored error (a failed load that started outside the menu, e.g. Enter on finish).
    void open_keep_error() noexcept
    {
        open_ = true;
        rows_drawn_ = 0;
    }
    void toggle() noexcept
    {
        open_ = !open_;
        rows_drawn_ = 0;
        if (open_) {
            error_.clear();
        }
    }

    [[nodiscard]] static constexpr std::size_t entry_count(std::size_t courses) noexcept { return courses + 1 + kAfterCourses; }

    [[nodiscard]] std::size_t selected() const noexcept { return selected_; }
    // The generated courses' entries (left and right change the selected one's choice).
    [[nodiscard]] MenuGenerated& generated() noexcept { return generated_; }
    // Left (-1) or right (1) on the selected entry: the random course's difficulty, or which saved course.
    void adjust(int delta, std::size_t courses) noexcept;

    // Moves the selection by `delta` entries (wrapping), skipping those that can't be chosen: locked courses, and the
    // saved courses' entries while there is nothing to load or save.
    void move(int delta, std::size_t courses, const Progress& progress) noexcept;

    // Selects the entry drawn under the window pixel (x, y), as the menu was last drawn since it opened. False, leaving
    // the selection, when there is none there or it is a locked course.
    bool select_at(float x, float y, std::size_t courses, const Progress& progress) noexcept;

    // What the selected entry does.
    [[nodiscard]] Choice activate(std::size_t courses) const noexcept;

    // A load failure's message, shown under the list until the menu closes.
    void set_error(std::string error) { error_ = std::move(error); }
    void clear_error() noexcept { error_.clear(); }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    // Draws the centred panel in `ui`'s units. `course_list` is kCourses in order; `current` is the course being
    // played, if any (marked); `progress` greys locked courses and shows each best (PLAN 10.3e); `ghost_on` and
    // `rumble_on` are the settings' entries.
    void draw(kiln::Ui& ui, std::span<const MenuCourse> course_list, std::optional<std::size_t> current,
              const Progress& progress, bool ghost_on, bool rumble_on);

private:
    [[nodiscard]] static Kind kind_of(std::size_t entry, std::size_t courses) noexcept;
    [[nodiscard]] bool selectable(std::size_t entry, std::size_t courses, const Progress& progress) const noexcept;

    MenuGenerated generated_;
    bool open_ = false;
    std::size_t selected_ = 0;
    // Where draw() put the entries, in pixels, for select_at(): their common sides, and each one's top and bottom.
    struct RowSpan {
        float top = 0.0f;
        float bottom = 0.0f;
    };
    std::array<RowSpan, kCourses.size() + 1 + kAfterCourses> row_spans_{}; // entry_count() isn't usable before the class is complete
    std::size_t rows_drawn_ = 0;
    float rows_left_ = 0.0f;
    float rows_right_ = 0.0f;
    std::string error_;
};

} // namespace taw
