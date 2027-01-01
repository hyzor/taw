#pragma once

// The menu over the paused game (PLAN 10.3d, 18.1, 18.2): a main screen and the screens under it, driven by the keys, a
// controller or the mouse (11.3).
//   Main: Resume, Restart, Courses, Marbles, Controls, Settings, Quit.
//   Controls (17.4): what the keys and a controller's buttons do. Only to read, for now.
//   Marbles (18.5): the designed marbles in a grid, the one in play marked, locked ones under a padlock.
//   Courses, Random and Saved: three tabs of one wide screen, a list on the left and the chosen course large on the right.
//   Random (PLAN Step 15) lists the difficulties to play a new course of, and saving the one being played.
//   Settings: the ghost's and the rumble's switches.
// The screens under the main one have an arrow back at their top left (user, 2026-12-24): the mouse alone is enough.
// Drawn with Kiln's own UI, the game dimmed behind it. Falls aren't shown here (user, 2026-12-22).

#include "marble_look.hpp"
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

// A shipped course as the menu lists it: its name, its difficulty as dots, how many stars it has, and (from Progress)
// its best time, its medal and the stars taken.
struct MenuCourse {
    std::string name;
    std::optional<std::uint8_t> difficulty; // its 1-5 rating (PLAN 10.10), if rated
    std::optional<MedalTimes> medals;       // its medal times (PLAN 10.5), if any
    std::uint32_t stars = 0;
};

// What the menu shows of generated courses, kept up to date by the game.
struct MenuGenerated {
    std::uint8_t difficulty = 2;        // of the last random course, or the next
    std::vector<MenuCourse> saved;      // the saved courses
    std::optional<std::size_t> playing; // the saved one being played, if it is one
    std::optional<std::size_t> picture; // the saved one whose picture is the Ui's extra one
    enum class Save : std::uint8_t { Nothing, Possible, Done } save = Save::Nothing; // of the course being played
};

// Whether a marble can be picked, and what it takes if not ("3 gold medals"). All can, until there is something to earn
// them with (PLAN 18.6).
struct MenuMarble {
    bool unlocked = true;
    std::string_view needs;
};

class Menu {
public:
    enum class Screen : std::uint8_t { Main, Courses, Random, Saved, Marbles, Controls, Settings, Count };
    enum class Kind : std::uint8_t {
        Resume, Restart, Courses, Marbles, Controls, Settings, Quit, // Main
        Tutorial, Course,                                 // Courses: the tutorial, then one for each shipped course
        Random, Save,                                     // Random: `Random` once for each difficulty
        Saved, Delete,                                    // Saved: one for each; Delete once it has been asked for
        Marble,                                           // Marbles: one for each
        Ghost, Rumble, Animations,                        // Settings
        None,                                             // nothing to do: a locked course or marble, or nothing listed
    };
    struct Choice {
        Kind kind = Kind::None;
        std::size_t index = 0; // the shipped or saved course, the marble, or the difficulty less one
    };

    [[nodiscard]] bool open() const noexcept { return open_; }
    // Opens on the main screen's first entry.
    void open_menu() noexcept
    {
        selected_[index(Screen::Main)] = 0;
        forget_pointer(); // it opens on the first entry, wherever the mouse lies
        enter(Screen::Main);
        open_ = true;
    }
    void close() noexcept { open_ = false; }
    // Opens on `screen` without clearing a stored error (a failed load that started outside the menu, e.g. Enter on
    // finish).
    void open_keep_error(Screen screen) noexcept
    {
        show(screen);
        open_ = true;
    }

    [[nodiscard]] Screen screen() const noexcept { return screen_; }
    // Goes to a screen, on the entry last selected there.
    void enter(Screen screen) noexcept
    {
        show(screen);
        error_.clear();
    }
    // To the course being played, on whichever tab lists it: `current` if it is a shipped one.
    void enter_courses(std::optional<std::size_t> current) noexcept;
    // The next (1) or previous (-1) of the three tabs; nothing on the other screens.
    void change_tab(int delta) noexcept;
    // One screen back; from the main one, closed. A question asked is answered with no first.
    void back() noexcept;

    [[nodiscard]] std::size_t entry_count(std::size_t courses) const noexcept;
    [[nodiscard]] std::size_t selected() const noexcept { return selected_[index(screen_)]; }
    void select(std::size_t entry) noexcept { selected_[index(screen_)] = entry; }
    [[nodiscard]] MenuGenerated& generated() noexcept { return generated_; }
    [[nodiscard]] std::array<MenuMarble, kNamedMarbles.size()>& marbles() noexcept { return marbles_; }

    // Moves the selection up (-1) or down (1), wrapping, skipping saving while there is nothing to save.
    void move(int delta, std::size_t courses) noexcept;
    // Left (-1) or right (1): the marbles' grid, else the tabs.
    void move_sideways(int delta) noexcept;

    // Asks whether to delete the selected saved course: activate() then gives Delete, and back() or moving on drops it.
    void ask_delete() noexcept;
    [[nodiscard]] bool asking() const noexcept { return asking_; }

    // Where the mouse is, in window pixels: what lies under it lights up, and a screen that opens under it selects the
    // entry there. Forgotten when the keys or the controller take over, so a mouse lying still doesn't get in their way.
    void point(float x, float y) noexcept { pointer_ = Point{.x = x, .y = y}; }
    void forget_pointer() noexcept { pointer_.reset(); }

    // The mouse at the window pixel (x, y), over the screen as last drawn since it was shown. select_at() selects the entry
    // there; false, leaving the selection, when there is none or it can't be chosen. click_at() presses a tab or a button:
    // Delete when that confirms deleting, else None.
    bool select_at(float x, float y, std::size_t courses) noexcept;
    [[nodiscard]] Kind click_at(float x, float y) noexcept;

    // What the selected entry does.
    [[nodiscard]] Choice activate(std::size_t courses, const Progress& progress) const noexcept;

    // A load failure's message, shown under the list until the menu closes.
    void set_error(std::string error) { error_ = std::move(error); }
    void clear_error() noexcept { error_.clear(); }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    // What draw() shows. `courses` is kCourses in order, `current` the one being played, if any; `progress` locks courses
    // and has each best (PLAN 10.3e); `ghost` and `rumble` are the settings' switches; `keys` names the controls.
    struct View {
        std::span<const MenuCourse> courses;
        std::optional<std::size_t> current;
        bool tutorial = false; // it is being played
        const Progress& progress;
        bool ghost = true;
        bool rumble = true;
        bool animations = true;
        std::optional<float> dt; // seconds since the last frame, for the motion (18.3); none: everything is where it ends up
        std::optional<std::size_t> marble; // in play, if it is one of kNamedMarbles
        InputHints keys;
        InputHints pad = kAnyPadHints; // a controller's buttons, whichever device is in use
    };
    void draw(kiln::Ui& ui, const View& view);
    // Whether the last draw() left something on its way. Only the drawing lags: input acts on where things end up.
    [[nodiscard]] bool moving() const noexcept { return slide_.moving() || glide_.moving; }

private:
    static constexpr std::size_t kMaxRows = 24; // drawn at once: a longer list scrolls
    struct Row;
    struct Area { // pixels
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
        [[nodiscard]] bool holds(float x, float y) const noexcept
        {
            return x >= left && x < right && y >= top && y < bottom;
        }
    };

    [[nodiscard]] static constexpr std::size_t index(Screen screen) noexcept { return static_cast<std::size_t>(screen); }
    void show(Screen screen) noexcept; // before open_ is set, so it knows an opening menu
    void forget_areas() noexcept
    {
        rows_drawn_ = 0;
        tab_areas_ = {};
        delete_area_ = keep_area_ = back_area_ = {};
    }
    [[nodiscard]] Kind kind_of(std::size_t entry, std::size_t courses) const noexcept;
    [[nodiscard]] bool selectable(std::size_t entry, std::size_t courses) const noexcept;
    [[nodiscard]] Row make_row(std::size_t entry, const View& view) const;
    // The entries from `first` on, `rows` of them, between `left` and `right`; returns the y below the last.
    float draw_rows(kiln::Ui& ui, std::span<const Row> rows, std::size_t first, float left, float right, float y,
                    const View& view);
    void draw_small(kiln::Ui& ui, const View& view);  // Main, Settings: a centred panel
    void draw_courses(kiln::Ui& ui, const View& view); // the three tabs
    void draw_marbles(kiln::Ui& ui, const View& view);
    void draw_controls(kiln::Ui& ui, const View& view);
    void draw_shipped(kiln::Ui& ui, const View& view, float x, float y, float width) const;
    // A labelled button from `x` on; returns where it is.
    [[nodiscard]] Area draw_button(kiln::Ui& ui, float x, float y, std::string_view label, const glm::vec4& color) const;
    void draw_back(kiln::Ui& ui, float x, float y); // the arrow, in a square as tall as a tab
    [[nodiscard]] bool pointed_at(const Area& area) const noexcept
    {
        return pointer_ && area.holds(pointer_->x, pointer_->y);
    }
    void draw_saved(kiln::Ui& ui, float x, float y, float width); // laid out like draw_shipped()
    void draw_hints(kiln::Ui& ui, const View& view) const;

    MenuGenerated generated_;
    std::array<MenuMarble, kNamedMarbles.size()> marbles_{};
    bool open_ = false;
    Screen screen_ = Screen::Main;
    std::array<std::size_t, static_cast<std::size_t>(Screen::Count)> selected_{}; // each screen keeps its own
    bool asking_ = false; // whether to delete the selected saved course
    std::size_t first_row_ = 0; // the first entry drawn, for a list that scrolls
    struct Point {
        float x = 0.0f;
        float y = 0.0f;
    };
    std::optional<Point> pointer_;
    bool fresh_ = true; // not drawn since it was shown
    // A shown screen fades in from a little off its place: from below as the menu opens, from the right going deeper or to
    // a later tab, else from the left. Between tabs only what is under them moves.
    struct Slide {
        static constexpr float kSeconds = 0.15f;
        float elapsed = kSeconds;
        float x = 0.0f; // where from, in units
        float y = 0.0f;
        bool under_tabs = false;
        [[nodiscard]] bool moving() const noexcept { return elapsed < kSeconds; }
        void apply(kiln::Ui& ui) const noexcept;
    };
    Slide slide_;
    // The highlight, on its way to the selected entry. Placed at once on a screen just shown.
    struct Glide {
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        bool placed = false;
        bool moving = false;
    };
    Glide glide_;
    // Moves the highlight on towards this place and draws it.
    void draw_highlight(kiln::Ui& ui, const View& view, const Glide& place, const kiln::UiPlateStyle& style);
    // Where draw() put things, for the mouse.
    std::array<Area, kMaxRows> row_areas_{};
    std::size_t rows_drawn_ = 0;
    std::array<Area, 3> tab_areas_{};
    Area delete_area_; // the button asking, or the one that says yes
    Area keep_area_;   // the one that says no
    Area back_area_;   // the arrow back to the main screen
    std::string error_;
};

} // namespace taw
