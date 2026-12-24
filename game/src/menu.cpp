#include "menu.hpp"

#include "hud.hpp"
#include "icons.hpp"
#include "level.hpp"

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <utility>

namespace taw {
namespace {

// Layout in Kiln UI units (1 unit = 1/1080 of the window height).
constexpr float kPadX = 40.0f;
constexpr float kPadY = 34.0f;
constexpr float kRowGap = 9.0f;
constexpr float kColumnGap = 36.0f; // between a course's name, difficulty and time
constexpr float kMedalGap = 14.0f;  // between its time and its medal
constexpr float kTitleGap = 26.0f;
// Of the title's line box: how far down its tallest letter ("t") starts, and the height its letters take.
constexpr float kTitleRise = 0.18f;
constexpr float kTitleShare = 0.62f;
constexpr int kDots = 5; // the difficulty scale
constexpr float kDotSize = 9.0f;
constexpr float kDotGap = 5.0f;
constexpr float kErrorGap = 12.0f;
// The course list is set apart from Resume above and Restart/Quit below: a gap with a thin line across its middle.
constexpr float kSectionGap = 30.0f;
constexpr float kSeparatorThickness = 1.5f;

constexpr kiln::UiPlateStyle kPanelStyle{.radius = 18.0f, .frame = 9.0f, .shadow = 34.0f};
constexpr std::string_view kTitle = "taw"; // as the logo writes it
constexpr glm::vec4 kTitleWood{0.30f, 0.115f, 0.045f, 1.0f};
constexpr glm::vec4 kDimColor{0.0f, 0.0f, 0.0f, 0.40f};
constexpr glm::vec4 kTextColor{0.72f, 0.71f, 0.67f, 1.0f};
constexpr glm::vec4 kSelectedColor{0.95f, 0.93f, 0.88f, 1.0f};
constexpr kiln::UiPlateStyle kSelectedStyle{
    .slate = {0.62f, 0.36f, 0.11f, 0.38f}, .radius = 7.0f, .frame = 0.0f, .shadow = 0.0f}; // brass over the slate
constexpr glm::vec4 kPlayingColor{0.95f, 0.66f, 0.26f, 1.0f}; // the course being played: amber
constexpr glm::vec4 kDotColor{0.80f, 0.58f, 0.28f, 1.0f};
constexpr glm::vec4 kEmptyDotColor{0.12f, 0.125f, 0.13f, 1.0f};
constexpr glm::vec4 kErrorColor{0.85f, 0.35f, 0.30f, 1.0f};
constexpr glm::vec4 kLockedColor{0.45f, 0.45f, 0.44f, 0.55f};
constexpr glm::vec4 kSeparatorColor{0.40f, 0.40f, 0.42f, 0.45f};

// The text right of a course's name: its best time, if any.
std::string course_time(std::size_t index, const Progress& progress)
{
    const std::optional<double>& best = progress.course(index).best_seconds;
    return progress.unlocked(index) && best ? std::format("{:.2f} s", *best) : std::string{};
}

// A course's 1-5 rating as so many of five dots.
void draw_difficulty(kiln::Ui& ui, float x, float centre_y, std::uint8_t difficulty, float alpha)
{
    for (int i = 0; i < kDots; ++i) {
        glm::vec4 color = std::cmp_less(i, difficulty) ? kDotColor : kEmptyDotColor;
        color.a *= alpha;
        ui.plate(x + (static_cast<float>(i) * (kDotSize + kDotGap)), centre_y - (kDotSize * 0.5f), kDotSize, kDotSize,
                 {.slate = color, .radius = kDotSize * 0.5f, .frame = 0.0f, .shadow = 0.0f});
    }
}

// The medal of a course's best (none while locked).
Medal course_medal(const MenuCourse& menu_course, std::size_t index, const Progress& progress) noexcept
{
    const std::optional<double>& best = progress.course(index).best_seconds;
    return progress.unlocked(index) && best && menu_course.medals ? medal_for(*best, *menu_course.medals) : Medal::None;
}

} // namespace

CourseMenu::Kind CourseMenu::kind_of(std::size_t entry, std::size_t courses) noexcept
{
    if (entry == 0) {
        return Kind::Resume;
    }
    if (entry <= courses) {
        return Kind::Course;
    }
    return static_cast<Kind>(static_cast<std::size_t>(Kind::Random) + (entry - courses - 1));
}

bool CourseMenu::selectable(std::size_t entry, std::size_t courses, const Progress& progress) const noexcept
{
    switch (kind_of(entry, courses)) {
    case Kind::Course:
        return progress.unlocked(entry - 1);
    case Kind::Saved:
        return !generated_.saved.empty();
    case Kind::Save:
        return generated_.save == MenuGenerated::Save::Possible;
    default:
        return true;
    }
}

void CourseMenu::adjust(int delta, std::size_t courses) noexcept
{
    const Kind kind = kind_of(selected_, courses);
    if (kind == Kind::Random) {
        generated_.difficulty = static_cast<std::uint8_t>(std::clamp(generated_.difficulty + delta, 1, kDots));
    } else if (kind == Kind::Saved && !generated_.saved.empty()) {
        const std::size_t count = generated_.saved.size();
        generated_.saved_index = (generated_.saved_index + (delta > 0 ? 1 : count - 1)) % count;
    }
}

bool CourseMenu::select_at(float x, float y, std::size_t courses, const Progress& progress) noexcept
{
    if (x < rows_left_ || x >= rows_right_) {
        return false;
    }
    for (std::size_t i = 0; i < rows_drawn_; ++i) {
        if (y >= row_spans_[i].top && y < row_spans_[i].bottom) {
            if (!selectable(i, courses, progress)) {
                return false;
            }
            selected_ = i;
            return true;
        }
    }
    return false;
}

void CourseMenu::move(int delta, std::size_t courses, const Progress& progress) noexcept
{
    const int count = static_cast<int>(entry_count(courses));
    int next = static_cast<int>(selected_);
    for (int step = 0; step < count; ++step) {
        next = (next + delta) % count;
        if (next < 0) {
            next += count;
        }
        if (selectable(static_cast<std::size_t>(next), courses, progress)) {
            break;
        }
    }
    selected_ = static_cast<std::size_t>(next);
}

CourseMenu::Choice CourseMenu::activate(std::size_t courses) const noexcept
{
    const Kind kind = kind_of(selected_, courses);
    return {.kind = kind, .course = kind == Kind::Course ? selected_ - 1 : 0};
}

void CourseMenu::draw(kiln::Ui& ui, std::span<const MenuCourse> course_list, std::optional<std::size_t> current,
                      const Progress& progress, bool ghost_on, bool rumble_on)
{
    const std::size_t courses = course_list.size();
    const std::size_t rows = entry_count(courses);
    const float line = ui.line_height();
    if (line <= 0.0f) {
        return;
    }

    constexpr std::size_t kMaxRows = entry_count(kCourses.size());
    if (rows > kMaxRows) {
        return; // more courses than the shipped catalog: not a list this menu draws
    }
    // Four columns: the names, then for courses their difficulty, best time and medal.
    std::array<std::string_view, kMaxRows> labels{};
    std::array<std::string, kMaxRows> times{};
    std::array<Medal, kMaxRows> medals{};
    labels[0] = "Resume";
    float time_width = ui.text_width("< >"); // what the random course's entry shows there
    float medal_width = 0.0f;
    for (std::size_t i = 0; i < courses; ++i) {
        labels[1 + i] = course_list[i].name;
        times[1 + i] = course_time(i, progress);
        time_width = std::max(time_width, ui.text_width(times[1 + i]));
        medals[1 + i] = course_medal(course_list[i], i, progress);
        if (medals[1 + i] != Medal::None) {
            medal_width = line; // a disc as tall as the row
        }
    }
    const bool any_saved = generated_.saved_index < generated_.saved.size();
    const std::string saved = any_saved ? std::format("Saved: {}", generated_.saved[generated_.saved_index]) : "No saved courses";
    const std::array<std::string_view, kAfterCourses> below{
        "Random course", saved, generated_.save == MenuGenerated::Save::Done ? "Course saved" : "Save this course", "Restart",
        "Next marble", ghost_on ? "Ghost: on" : "Ghost: off", rumble_on ? "Rumble: on" : "Rumble: off", "Quit"};
    std::ranges::copy(below, labels.begin() + static_cast<std::ptrdiff_t>(1 + courses));
    float name_width = 0.0f;
    for (std::size_t i = 0; i < rows; ++i) {
        name_width = std::max(name_width, ui.text_width(labels[i]));
    }
    const float dots_width = (static_cast<float>(kDots) * (kDotSize + kDotGap)) - kDotGap;
    const float time_column = time_width > 0.0f ? kColumnGap + time_width : 0.0f;
    const float medal_column = medal_width > 0.0f ? kMedalGap + medal_width : 0.0f;
    const float title_width = ui.text_width(kTitle, kiln::Ui::TextSize::Title);
    const float content_width =
        std::max({name_width + kColumnGap + dots_width + time_column + medal_column, title_width,
                  error_.empty() ? 0.0f : ui.text_width(error_)});

    const float width = content_width + (2.0f * kPadX);
    // Separators after Resume, the last course (one place when there are none) and the generated courses' entries.
    const float separators = (courses > 0 ? 3.0f : 2.0f) * (kSectionGap - kRowGap);
    // The title's line box has room for ascenders and descenders that "taw" doesn't use: its letters take less.
    const float title_line = ui.line_height(kiln::Ui::TextSize::Title);
    const float title_height = title_line * kTitleShare;
    const float height = (2.0f * kPadY) + title_height + kTitleGap + (static_cast<float>(rows) * (line + kRowGap)) -
                         kRowGap + separators + (error_.empty() ? 0.0f : kErrorGap + line);
    const float x = (ui.width_units() - width) * 0.5f;
    const float y = (kiln::Ui::kHeightUnits - height) * 0.5f;
    const float left = x + kPadX;
    const float right = x + width - kPadX;

    ui.panel(0.0f, 0.0f, ui.width_units(), kiln::Ui::kHeightUnits, kDimColor); // the paused game, set back
    ui.plate(x, y, width, height, kPanelStyle);
    ui.carved_text(x + (width * 0.5f), y + kPadY - (title_line * kTitleRise), kTitle, kTitleWood,
                   kiln::Ui::Align::Center);
    float row_y = y + kPadY + title_height + kTitleGap;
    // The mouse finds an entry anywhere across the panel's highlight, and between two at their halfway line.
    const float pixels = 1.0f / ui.pixel();
    rows_left_ = (x + (kPadX * 0.5f)) * pixels;
    rows_right_ = (x + width - (kPadX * 0.5f)) * pixels;
    rows_drawn_ = rows;
    for (std::size_t i = 0; i < rows; ++i) {
        row_spans_[i] = {.top = (row_y - (kRowGap * 0.5f)) * pixels,
                         .bottom = (row_y + line + (kRowGap * 0.5f)) * pixels};
        if (i == selected_) {
            ui.plate(x + (kPadX * 0.5f), row_y - 3.0f, width - kPadX, line + 6.0f, kSelectedStyle);
        }
        const bool course_row = i >= 1 && i <= courses;
        const bool locked = !selectable(i, courses, progress);
        const bool playing = course_row && current == i - 1;
        ui.text(left, row_y, labels[i],
                locked         ? kLockedColor
                : playing      ? kPlayingColor
                : i == selected_ ? kSelectedColor
                                 : kTextColor);
        const std::optional<std::uint8_t> difficulty = course_row                                     ? course_list[i - 1].difficulty
                                                       : kind_of(i, courses) == Kind::Random ? std::optional{generated_.difficulty}
                                                                                             : std::nullopt;
        // What left and right change, while its entry is selected.
        const Kind kind = kind_of(i, courses);
        if (i == selected_ && (kind == Kind::Random || (kind == Kind::Saved && generated_.saved.size() > 1))) {
            ui.text(right - medal_column, row_y, "< >", kDotColor, kiln::Ui::Align::Right);
        }
        if (difficulty) {
            draw_difficulty(ui, right - medal_column - time_column - dots_width, row_y + (line * 0.5f),
                            *difficulty, locked ? kLockedColor.a : 1.0f);
        }
        ui.text(right - medal_column, row_y, times[i], i == selected_ ? kSelectedColor : kTextColor,
                kiln::Ui::Align::Right);
        if (const std::optional<std::uint32_t> disc = medal_disc_icon(medals[i])) {
            ui.icon(right - line, row_y, line, *disc);
        }
        row_y += line + kRowGap;
        if (i == 0 || i == courses || kind_of(i, courses) == Kind::Save) {
            // Centred in the gap left by the row gap and the section gap together.
            const float gap = kSectionGap - kRowGap;
            // At least one physical pixel, so a short window doesn't lose the line between pixel centres.
            const float thickness = std::max(kSeparatorThickness, ui.pixel());
            ui.panel(left, row_y - kRowGap + ((kSectionGap - thickness) * 0.5f), content_width, thickness,
                     kSeparatorColor);
            row_y += gap;
        }
    }
    if (!error_.empty()) {
        ui.text(left, row_y - kRowGap + kErrorGap, error_, kErrorColor);
    }
}

} // namespace taw
