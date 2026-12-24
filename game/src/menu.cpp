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
// Groups of entries are set apart: a gap with a thin line across its middle.
constexpr float kSectionGap = 30.0f;
constexpr float kSeparatorThickness = 1.5f;

constexpr kiln::UiPlateStyle kPanelStyle{.radius = 18.0f, .frame = 9.0f, .shadow = 34.0f};
constexpr std::string_view kTitle = "taw"; // as the logo writes it; the screens under it have plain headings
constexpr float kMinContentWidth = 340.0f; // so the panel doesn't shrink to a sliver on the shorter screens
constexpr float kHintBottom = 54.0f;       // from the window's bottom to the hints'
constexpr float kHintGap = 40.0f;
constexpr glm::vec4 kTitleWood{0.30f, 0.115f, 0.045f, 1.0f};
constexpr glm::vec4 kDimColor{0.0f, 0.0f, 0.0f, 0.40f};
constexpr glm::vec4 kTextColor{0.72f, 0.71f, 0.67f, 1.0f};
constexpr glm::vec4 kSelectedColor{0.95f, 0.93f, 0.88f, 1.0f};
constexpr kiln::UiPlateStyle kSelectedStyle{
    .slate = {0.62f, 0.36f, 0.11f, 0.38f}, .radius = 7.0f, .frame = 0.0f, .shadow = 0.0f}; // brass over the slate
constexpr kiln::UiPlateStyle kHintStyle{.radius = 9.0f, .frame = 0.0f, .shadow = 0.0f};
constexpr glm::vec4 kPlayingColor{0.95f, 0.66f, 0.26f, 1.0f}; // the course being played, headings and keys: amber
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

Menu::Kind Menu::kind_of(Screen screen, std::size_t entry, std::size_t courses) noexcept
{
    // Each screen's entries in order; the courses' follow the shipped ones.
    static constexpr std::array kMain{Kind::Resume, Kind::Restart, Kind::Courses, Kind::Marble, Kind::Settings, Kind::Quit};
    static constexpr std::array kAfterCourses{Kind::Random, Kind::Saved, Kind::Save};
    static constexpr std::array kSettings{Kind::Ghost, Kind::Rumble};
    static_assert(entry_count(Screen::Main, 0) == kMain.size() && entry_count(Screen::Courses, 0) == kAfterCourses.size() &&
                  entry_count(Screen::Settings, 0) == kSettings.size());
    const auto at = [](const auto& kinds, std::size_t i) { return kinds[std::min(i, kinds.size() - 1)]; };
    switch (screen) {
    case Screen::Courses:
        return entry < courses ? Kind::Course : at(kAfterCourses, entry - courses);
    case Screen::Settings:
        return at(kSettings, entry);
    default:
        return at(kMain, entry);
    }
}

bool Menu::selectable(std::size_t entry, std::size_t courses, const Progress& progress) const noexcept
{
    switch (kind_of(screen_, entry, courses)) {
    case Kind::Course:
        return progress.unlocked(entry);
    case Kind::Saved:
        return !generated_.saved.empty();
    case Kind::Save:
        return generated_.save == MenuGenerated::Save::Possible;
    default:
        return true;
    }
}

void Menu::adjust(int delta, std::size_t courses) noexcept
{
    const Kind kind = kind_of(screen_, selected(), courses);
    if (kind == Kind::Random) {
        generated_.difficulty = static_cast<std::uint8_t>(std::clamp(generated_.difficulty + delta, 1, kDots));
    } else if (kind == Kind::Saved && !generated_.saved.empty()) {
        const std::size_t count = generated_.saved.size();
        generated_.saved_index = (generated_.saved_index + (delta > 0 ? 1 : count - 1)) % count;
    }
}

bool Menu::select_at(float x, float y, std::size_t courses, const Progress& progress) noexcept
{
    if (x < rows_left_ || x >= rows_right_) {
        return false;
    }
    for (std::size_t i = 0; i < rows_drawn_; ++i) {
        if (y >= row_spans_[i].top && y < row_spans_[i].bottom) {
            if (!selectable(i, courses, progress)) {
                return false;
            }
            selected_[index(screen_)] = i;
            return true;
        }
    }
    return false;
}

void Menu::move(int delta, std::size_t courses, const Progress& progress) noexcept
{
    const int count = static_cast<int>(entry_count(screen_, courses));
    int next = static_cast<int>(selected());
    for (int step = 0; step < count; ++step) {
        next = (next + delta) % count;
        if (next < 0) {
            next += count;
        }
        if (selectable(static_cast<std::size_t>(next), courses, progress)) {
            break;
        }
    }
    selected_[index(screen_)] = static_cast<std::size_t>(next);
}

Menu::Choice Menu::activate(std::size_t courses) const noexcept
{
    const Kind kind = kind_of(screen_, selected(), courses);
    return {.kind = kind, .course = kind == Kind::Course ? selected() : 0};
}

void Menu::draw(kiln::Ui& ui, std::span<const MenuCourse> course_list, std::optional<std::size_t> current,
                const Progress& progress, bool ghost_on, bool rumble_on, const InputHints& keys)
{
    using TextSize = kiln::Ui::TextSize;
    const std::size_t courses = course_list.size();
    const std::size_t rows = entry_count(screen_, courses);
    const float line = ui.line_height();
    if (line <= 0.0f || rows > kMaxRows) {
        return; // nothing to measure with yet, or more courses than the shipped catalog
    }

    // Up to four columns: the name, then a course's difficulty, its best time or a setting's value, and a medal.
    struct Row {
        std::string label;
        std::string value;
        std::optional<std::uint8_t> difficulty;
        Medal medal = Medal::None;
        bool playing = false;
        bool choices = false; // left and right change it while it is selected
        bool group_end = false;
    };
    std::array<Row, kMaxRows> list{};
    for (std::size_t i = 0; i < rows; ++i) {
        Row& row = list[i];
        switch (kind_of(screen_, i, courses)) {
        case Kind::Resume:
            row.label = "Resume";
            break;
        case Kind::Restart:
            row = {.label = "Restart", .group_end = true};
            break;
        case Kind::Courses:
            row.label = "Courses";
            break;
        case Kind::Marble:
            row.label = "Next marble";
            break;
        case Kind::Settings:
            row = {.label = "Settings", .group_end = true};
            break;
        case Kind::Quit:
            row.label = "Quit";
            break;
        case Kind::Course:
            row = {.label = course_list[i].name,
                   .value = course_time(i, progress),
                   .difficulty = course_list[i].difficulty,
                   .medal = course_medal(course_list[i], i, progress),
                   .playing = current == i,
                   .group_end = i + 1 == courses};
            break;
        case Kind::Random:
            row = {.label = "Random course", .difficulty = generated_.difficulty, .choices = true};
            break;
        case Kind::Saved: {
            const bool any = generated_.saved_index < generated_.saved.size();
            row = {.label = any ? std::format("Saved: {}", generated_.saved[generated_.saved_index]) : "No saved courses",
                   .choices = generated_.saved.size() > 1};
            break;
        }
        case Kind::Save:
            row.label = generated_.save == MenuGenerated::Save::Done ? "Course saved" : "Save this course";
            break;
        case Kind::Ghost:
            row = {.label = "Ghost", .value = ghost_on ? "on" : "off"};
            break;
        case Kind::Rumble:
            row = {.label = "Rumble", .value = rumble_on ? "on" : "off"};
            break;
        }
    }

    float name_width = 0.0f;
    float value_width = 0.0f;
    float medal_width = 0.0f;
    float dots_width = 0.0f;
    float separators = 0.0f;
    for (const Row& row : std::span{list}.first(rows)) {
        name_width = std::max(name_width, ui.text_width(row.label));
        value_width = std::max({value_width, ui.text_width(row.value), row.choices ? ui.text_width("< >") : 0.0f});
        if (row.medal != Medal::None) {
            medal_width = line; // a disc as tall as the row
        }
        if (row.difficulty) {
            dots_width = (static_cast<float>(kDots) * (kDotSize + kDotGap)) - kDotGap;
        }
        separators += row.group_end ? kSectionGap - kRowGap : 0.0f;
    }
    const float dots_column = dots_width > 0.0f ? kColumnGap + dots_width : 0.0f;
    const float value_column = value_width > 0.0f ? kColumnGap + value_width : 0.0f;
    const float medal_column = medal_width > 0.0f ? kMedalGap + medal_width : 0.0f;

    // The main screen is headed by the game's name in wood, the others by what they are.
    const bool main = screen_ == Screen::Main;
    const std::string_view heading = screen_ == Screen::Courses ? "Courses" : "Settings";
    const float title_width = main ? ui.text_width(kTitle, TextSize::Title) : ui.text_width(heading, TextSize::Medium);
    const float content_width =
        std::max({kMinContentWidth, name_width + dots_column + value_column + medal_column, title_width,
                  error_.empty() ? 0.0f : ui.text_width(error_)});

    const float width = content_width + (2.0f * kPadX);
    // The title's line box has room for ascenders and descenders that "taw" doesn't use: its letters take less.
    const float title_line = ui.line_height(TextSize::Title);
    const float title_height = main ? title_line * kTitleShare : ui.line_height(TextSize::Medium);
    const float height = (2.0f * kPadY) + title_height + kTitleGap + (static_cast<float>(rows) * (line + kRowGap)) -
                         kRowGap + separators + (error_.empty() ? 0.0f : kErrorGap + line);
    const float x = (ui.width_units() - width) * 0.5f;
    const float y = (kiln::Ui::kHeightUnits - height) * 0.5f;
    const float left = x + kPadX;
    const float right = x + width - kPadX;

    ui.panel(0.0f, 0.0f, ui.width_units(), kiln::Ui::kHeightUnits, kDimColor); // the paused game, set back
    ui.plate(x, y, width, height, kPanelStyle);
    if (main) {
        ui.carved_text(x + (width * 0.5f), y + kPadY - (title_line * kTitleRise), kTitle, kTitleWood,
                       kiln::Ui::Align::Center);
    } else {
        ui.text(x + (width * 0.5f), y + kPadY, heading, kPlayingColor, kiln::Ui::Align::Center, TextSize::Medium);
    }
    float row_y = y + kPadY + title_height + kTitleGap;
    // The mouse finds an entry anywhere across the panel's highlight, and between two at their halfway line.
    const float pixels = 1.0f / ui.pixel();
    rows_left_ = (x + (kPadX * 0.5f)) * pixels;
    rows_right_ = (x + width - (kPadX * 0.5f)) * pixels;
    rows_drawn_ = rows;
    for (std::size_t i = 0; i < rows; ++i) {
        const Row& row = list[i];
        const bool chosen = i == selected();
        const bool locked = !selectable(i, courses, progress);
        row_spans_[i] = {.top = (row_y - (kRowGap * 0.5f)) * pixels,
                         .bottom = (row_y + line + (kRowGap * 0.5f)) * pixels};
        if (chosen) {
            ui.plate(x + (kPadX * 0.5f), row_y - 3.0f, width - kPadX, line + 6.0f, kSelectedStyle);
        }
        ui.text(left, row_y, row.label,
                locked        ? kLockedColor
                : row.playing ? kPlayingColor
                : chosen      ? kSelectedColor
                              : kTextColor);
        if (row.difficulty) {
            draw_difficulty(ui, right - medal_column - value_column - dots_width, row_y + (line * 0.5f),
                            *row.difficulty, locked ? kLockedColor.a : 1.0f);
        }
        if (chosen && row.choices) {
            ui.text(right - medal_column, row_y, "< >", kDotColor, kiln::Ui::Align::Right);
        } else {
            ui.text(right - medal_column, row_y, row.value, chosen ? kSelectedColor : kTextColor,
                    kiln::Ui::Align::Right);
        }
        if (const std::optional<std::uint32_t> disc = medal_disc_icon(row.medal)) {
            ui.icon(right - line, row_y, line, *disc);
        }
        row_y += line + kRowGap;
        if (row.group_end) {
            // At least one physical pixel, so a short window doesn't lose the line between pixel centres.
            const float thickness = std::max(kSeparatorThickness, ui.pixel());
            ui.panel(left, row_y - kRowGap + ((kSectionGap - thickness) * 0.5f), content_width, thickness,
                     kSeparatorColor);
            row_y += kSectionGap - kRowGap;
        }
    }
    if (!error_.empty()) {
        ui.text(left, row_y - kRowGap + kErrorGap, error_, kErrorColor);
    }

    // What the buttons do here, along the bottom, named after the device used last.
    struct Hint {
        std::string_view key;
        std::string_view does;
    };
    const std::array hints{Hint{.key = keys.next, .does = " select"}, Hint{.key = keys.back, .does = main ? " resume" : " back"}};
    float hints_width = -kHintGap;
    for (const Hint& hint : hints) {
        hints_width += ui.text_width(hint.key) + ui.text_width(hint.does) + kHintGap;
    }
    float hint_x = (ui.width_units() - hints_width) * 0.5f;
    const float hint_y = kiln::Ui::kHeightUnits - kHintBottom - line;
    ui.plate(hint_x - kHintGap, hint_y - 8.0f, hints_width + (2.0f * kHintGap), line + 16.0f, kHintStyle);
    for (const Hint& hint : hints) {
        ui.text(hint_x, hint_y, hint.key, kPlayingColor);
        hint_x += ui.text_width(hint.key);
        ui.text(hint_x, hint_y, hint.does, kTextColor);
        hint_x += ui.text_width(hint.does) + kHintGap;
    }
}

} // namespace taw
