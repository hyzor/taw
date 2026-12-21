#include "menu.hpp"

#include "hud.hpp"
#include "level.hpp"

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <utility>

namespace taw {
namespace {

// Layout in Kiln UI units (1 unit = 1/1080 of the window height).
constexpr float kPadX = 28.0f;
constexpr float kPadY = 20.0f;
constexpr float kRowGap = 4.0f;
constexpr float kMedalGap = 14.0f; // between a course's label and its best's medal
constexpr float kErrorGap = 12.0f;
// The course list is set apart from Resume above and Restart/Quit below: a gap with a thin line across its middle.
constexpr float kSectionGap = 22.0f;
constexpr float kSeparatorThickness = 1.5f;

constexpr glm::vec4 kPanelColor{0.008f, 0.010f, 0.014f, 0.88f};
constexpr glm::vec4 kTitleColor{0.86f, 0.84f, 0.78f, 1.0f};
constexpr glm::vec4 kTextColor{0.72f, 0.71f, 0.67f, 1.0f};
constexpr glm::vec4 kSelectedColor{0.95f, 0.93f, 0.88f, 1.0f};
constexpr glm::vec4 kSelectedBackground{0.30f, 0.32f, 0.38f, 0.85f};
constexpr glm::vec4 kErrorColor{0.85f, 0.35f, 0.30f, 1.0f};
constexpr glm::vec4 kLockedColor{0.45f, 0.45f, 0.44f, 0.55f};
constexpr glm::vec4 kSeparatorColor{0.40f, 0.40f, 0.42f, 0.45f};

std::string_view current_suffix(std::size_t index, std::optional<std::size_t> current) noexcept
{
    return current.has_value() && *current == index ? "  · playing" : "";
}

std::string course_label(const MenuCourse& menu_course, std::size_t index, std::optional<std::size_t> current,
                         const Progress& progress)
{
    const std::string_view name = menu_course.name;
    const bool locked = !progress.unlocked(index);
    const CourseProgress& course = progress.course(index);
    std::string label{name};
    label += std::format(" · {}", menu_course.difficulty ? difficulty_name(*menu_course.difficulty) : "unrated");
    if (locked) {
        label += " · locked";
    } else if (course.best_seconds.has_value() && !menu_course.counts_falls) {
        label += std::format(" · {:.2f} s", *course.best_seconds);
    } else if (course.best_seconds.has_value()) {
        label += std::format(" · {:.2f} s · {} {}", *course.best_seconds, course.best_falls,
                             course.best_falls == 1 ? "fall" : "falls");
    }
    label += current_suffix(index, current);
    return label;
}

// The medal of a course's best (none while locked).
Medal course_medal(const MenuCourse& menu_course, std::size_t index, const Progress& progress) noexcept
{
    const std::optional<double>& best = progress.course(index).best_seconds;
    return progress.unlocked(index) && best && menu_course.medals ? medal_for(*best, *menu_course.medals) : Medal::None;
}

} // namespace

void CourseMenu::move(int delta, std::size_t courses, const Progress& progress) noexcept
{
    const auto selectable = [&](std::size_t entry) {
        // Resume (0), Restart (courses+1), Ghost (courses+2) and Quit (courses+3) always; a course only when unlocked.
        return entry == 0 || entry > courses || progress.unlocked(entry - 1);
    };
    const int count = static_cast<int>(entry_count(courses));
    int next = static_cast<int>(selected_);
    for (int step = 0; step < count; ++step) {
        next = (next + delta) % count;
        if (next < 0) {
            next += count;
        }
        if (selectable(static_cast<std::size_t>(next))) {
            break;
        }
    }
    selected_ = static_cast<std::size_t>(next);
}

CourseMenu::Choice CourseMenu::activate(std::size_t courses) const noexcept
{
    if (selected_ == 0) {
        return {.kind = Kind::Resume};
    }
    if (selected_ <= courses) {
        return {.kind = Kind::Course, .course = selected_ - 1};
    }
    if (selected_ == courses + 1) {
        return {.kind = Kind::Restart};
    }
    if (selected_ == courses + 2) {
        return {.kind = Kind::Ghost};
    }
    return {.kind = Kind::Quit};
}

void CourseMenu::draw(kiln::Ui& ui, std::span<const MenuCourse> course_list, std::optional<std::size_t> current,
                      const Progress& progress, bool ghost_on) const
{
    const std::size_t courses = course_list.size();
    const std::size_t rows = entry_count(courses);
    const float line = ui.line_height();
    if (line <= 0.0f) {
        return;
    }

    std::array<std::string, entry_count(kCourses.size())> labels{};
    if (rows > labels.size()) {
        return; // more courses than the shipped catalog: not a list this menu draws
    }
    labels[0] = "Resume";
    for (std::size_t i = 0; i < courses; ++i) {
        labels[1 + i] = course_label(course_list[i], i, current, progress);
    }
    labels[1 + courses] = "Restart course";
    labels[2 + courses] = ghost_on ? "Ghost: on" : "Ghost: off";
    labels[3 + courses] = "Quit";

    float content_width = ui.text_width("Taw");
    // Medals sit in a column of their own, right of the labels.
    std::array<Medal, entry_count(kCourses.size())> medals{};
    float medal_width = 0.0f;
    for (std::size_t i = 0; i < courses; ++i) {
        medals[1 + i] = course_medal(course_list[i], i, progress);
        if (medals[1 + i] != Medal::None) {
            medal_width = std::max(medal_width, kMedalGap + ui.text_width(medal_name(medals[1 + i])));
        }
    }
    for (std::size_t i = 0; i < rows; ++i) {
        content_width = std::max(content_width, ui.text_width(labels[i]) + medal_width);
    }
    const float error_width = error_.empty() ? 0.0f : ui.text_width(error_);
    content_width = std::max(content_width, error_width);

    const float width = content_width + (2.0f * kPadX);
    // Separators after Resume and after the last course: one place when there are no courses.
    const float separators = (courses > 0 ? 2.0f : 1.0f) * (kSectionGap - kRowGap);
    const float height = (2.0f * kPadY) + line + kRowGap + (static_cast<float>(rows) * (line + kRowGap)) -
                         kRowGap + separators + (error_.empty() ? 0.0f : kErrorGap + line);
    const float x = (ui.width_units() - width) * 0.5f;
    const float y = (kiln::Ui::kHeightUnits - height) * 0.5f;

    ui.panel(x, y, width, height, kPanelColor);
    ui.text(x + width * 0.5f, y + kPadY, "Taw", kTitleColor, kiln::Ui::Align::Center);
    float row_y = y + kPadY + line + kRowGap;
    for (std::size_t i = 0; i < rows; ++i) {
        if (i == selected_) {
            ui.panel(x + kPadX * 0.5f, row_y - 2.0f, width - kPadX, line + 4.0f, kSelectedBackground);
        }
        const bool locked = i >= 1 && i <= courses && !progress.unlocked(i - 1);
        const glm::vec4 color = locked ? kLockedColor : (i == selected_ ? kSelectedColor : kTextColor);
        ui.text(x + kPadX, row_y, labels[i], color);
        if (medals[i] != Medal::None) {
            ui.text(x + width - kPadX, row_y, medal_name(medals[i]), medal_color(medals[i]), kiln::Ui::Align::Right);
        }
        row_y += line + kRowGap;
        if (i == 0 || i == courses) {
            // Centred in the gap left by the row gap and the section gap together.
            const float gap = kSectionGap - kRowGap;
            // At least one physical pixel, so a short window doesn't lose the line between pixel centres.
            const float thickness = std::max(kSeparatorThickness, ui.pixel());
            ui.panel(x + kPadX, row_y - kRowGap + ((kSectionGap - thickness) * 0.5f), width - (2.0f * kPadX),
                     thickness, kSeparatorColor);
            row_y += gap;
        }
    }
    if (!error_.empty()) {
        ui.text(x + kPadX, row_y - kRowGap + kErrorGap, error_, kErrorColor);
    }
}

} // namespace taw
