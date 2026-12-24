#pragma once

// The menu over the paused game (PLAN 10.3d, 18.1): a main screen and the screens under it, each a centred panel with a
// list of entries, driven by up/down/Enter/Esc, a controller or the mouse (11.3).
//   Main: Resume, Restart, Courses, the marble's look, Settings, Quit.
//   Courses: the shipped ones (the current one marked), then a random one, the saved ones (PLAN Step 15; left and right
//   choose the difficulty and the course) and saving the one being played.
//   Settings: the ghost's and the rumble's switches.
// Drawn with Kiln's own UI, the game dimmed behind it. Falls aren't shown here (user, 2026-12-22).

#include "medals.hpp"
#include "progress.hpp"
#include "run.hpp"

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

class Menu {
public:
    enum class Screen : std::uint8_t { Main, Courses, Settings, Count };
    enum class Kind : std::uint8_t {
        Resume, Restart, Courses, Marble, Settings, Quit, // Main
        Course, Random, Saved, Save,                      // Courses: `Course` once for each shipped one
        Ghost, Rumble,                                    // Settings
    };
    struct Choice {
        Kind kind = Kind::Resume;
        std::size_t course = 0; // when kind is Course
    };

    [[nodiscard]] bool open() const noexcept { return open_; }
    // Opens on the main screen's first entry.
    void open_menu() noexcept
    {
        open_ = true;
        selected_[index(Screen::Main)] = 0;
        show(Screen::Main);
        error_.clear();
    }
    void close() noexcept { open_ = false; }
    // Opens on the courses without clearing a stored error (a failed load that started outside the menu, e.g. Enter on
    // finish).
    void open_keep_error() noexcept
    {
        open_ = true;
        show(Screen::Courses);
    }

    [[nodiscard]] Screen screen() const noexcept { return screen_; }
    // Goes to a screen under the main one, on the entry last selected there.
    void enter(Screen screen) noexcept
    {
        show(screen);
        error_.clear();
    }
    // To the courses, on the one being played, if it is a shipped one.
    void enter_courses(std::optional<std::size_t> current) noexcept
    {
        if (current) {
            selected_[index(Screen::Courses)] = *current;
        }
        enter(Screen::Courses);
    }
    // One screen back; from the main one, closed.
    void back() noexcept
    {
        if (screen_ == Screen::Main) {
            close();
        } else {
            enter(Screen::Main);
        }
    }

    [[nodiscard]] static constexpr std::size_t entry_count(Screen screen, std::size_t courses) noexcept
    {
        switch (screen) {
        case Screen::Courses:
            return courses + 3;
        case Screen::Settings:
            return 2;
        default:
            return 6;
        }
    }

    [[nodiscard]] std::size_t selected() const noexcept { return selected_[index(screen_)]; }
    // The generated courses' entries (left and right change the selected one's choice).
    [[nodiscard]] MenuGenerated& generated() noexcept { return generated_; }
    // Left (-1) or right (1) on the selected entry: the random course's difficulty, or which saved course.
    void adjust(int delta, std::size_t courses) noexcept;

    // Moves the selection by `delta` entries (wrapping), skipping those that can't be chosen: locked courses, and the
    // saved courses' entries while there is nothing to load or save.
    void move(int delta, std::size_t courses, const Progress& progress) noexcept;

    // Selects the entry drawn under the window pixel (x, y), as this screen was last drawn since it was shown. False,
    // leaving the selection, when there is none there or it is a locked course.
    bool select_at(float x, float y, std::size_t courses, const Progress& progress) noexcept;

    // What the selected entry does.
    [[nodiscard]] Choice activate(std::size_t courses) const noexcept;

    // A load failure's message, shown under the list until the menu closes.
    void set_error(std::string error) { error_ = std::move(error); }
    void clear_error() noexcept { error_.clear(); }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    // Draws the screen shown in `ui`'s units. `course_list` is kCourses in order; `current` is the course being played,
    // if any (marked); `progress` greys locked courses and shows each best (PLAN 10.3e); `ghost_on` and `rumble_on` are
    // the settings' switches; `keys` names the controls in the hints.
    void draw(kiln::Ui& ui, std::span<const MenuCourse> course_list, std::optional<std::size_t> current,
              const Progress& progress, bool ghost_on, bool rumble_on, const InputHints& keys);

private:
    [[nodiscard]] static constexpr std::size_t index(Screen screen) noexcept { return static_cast<std::size_t>(screen); }
    static constexpr std::size_t kMaxRows = kCourses.size() + 3; // the courses' screen is the longest

    void show(Screen screen) noexcept
    {
        screen_ = screen;
        rows_drawn_ = 0; // the mouse finds nothing until this screen is drawn
    }
    [[nodiscard]] static Kind kind_of(Screen screen, std::size_t entry, std::size_t courses) noexcept;
    [[nodiscard]] bool selectable(std::size_t entry, std::size_t courses, const Progress& progress) const noexcept;

    MenuGenerated generated_;
    bool open_ = false;
    Screen screen_ = Screen::Main;
    std::array<std::size_t, static_cast<std::size_t>(Screen::Count)> selected_{}; // each screen keeps its own
    // Where draw() put the entries, in pixels, for select_at(): their common sides, and each one's top and bottom.
    struct RowSpan {
        float top = 0.0f;
        float bottom = 0.0f;
    };
    std::array<RowSpan, kMaxRows> row_spans_{};
    std::size_t rows_drawn_ = 0;
    float rows_left_ = 0.0f;
    float rows_right_ = 0.0f;
    std::string error_;
};

} // namespace taw
