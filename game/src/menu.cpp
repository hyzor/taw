#include "menu.hpp"

#include "hud.hpp"
#include "icons.hpp"
#include "level.hpp"
#include "ui_style.hpp"

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <format>
#include <string>
#include <utility>

namespace taw {
namespace {

// Layout in Kiln UI units (1 unit = 1/1080 of the window height).
constexpr float kPadX = kWindowFrame + 36.0f; // from the panel's edge to its text
constexpr float kBleed = 20.0f;              // the highlight's reach beyond the text
constexpr float kPadY = kWindowFrame + 25.0f;
constexpr float kRowGap = 9.0f;
constexpr float kColumnGap = 36.0f; // between an entry's columns
constexpr float kMedalGap = 14.0f;  // between its time and its medal
constexpr float kIconShare = 1.3f;  // an entry's icon, in line heights: a little into the gaps around it
constexpr float kIconGap = 14.0f;   // between it and the label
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

constexpr std::string_view kTitle = "taw"; // as the logo writes it; the screens under it have plain headings
constexpr float kMinContentWidth = 340.0f; // so the panel doesn't shrink to a sliver on the shorter screens
constexpr float kHintBottom = 54.0f;       // from the window's bottom to the hints'
constexpr float kHintGap = 40.0f;
// The courses' wide screen: the list, and the chosen course beside it.
constexpr float kWideWidth = 1480.0f + (2.0f * kPadX); // the frame never takes from what is in it
constexpr float kWideMargin = 40.0f;  // to the window's sides, when that is narrower
constexpr float kWideRise = 30.0f;    // above the middle, clear of the hints
constexpr float kListWidth = 470.0f;
constexpr float kListGap = 50.0f;     // between the list and the course
constexpr float kLeastDetail = 200.0f; // a window too narrow for this shows the list alone
constexpr float kTabGap = 46.0f;
constexpr float kTabPad = 18.0f;
constexpr float kBackGap = 14.0f; // between the back arrow and the first tab
constexpr float kPictureRadius = 10.0f;
constexpr float kPictureAspect = 16.0f / 9.0f;
constexpr float kDetailGap = 18.0f;
constexpr float kButtonPad = 20.0f;
constexpr float kButtonPadY = 8.0f;
constexpr kiln::UiPlateStyle kButtonStyle = plate_style({
    .slate = {0.05f, 0.055f, 0.06f, 1.0f}, .radius = 9.0f, .frame = 2.0f, .shadow = 0.0f});
// The motion (Menu::Slide, Menu::Glide).
constexpr float kSlide = 40.0f;
constexpr float kGlideRate = 30.0f; // a second: nine tenths of the way in 0.08 s
constexpr float kLongestStep = 1.0f / 30.0f; // after a hitch (a course or picture loaded) it still shows

// The marbles' grid.
constexpr std::size_t kMarbleColumns = 4;
constexpr float kCellWidth = 240.0f;
constexpr float kLeastCellWidth = 80.0f;
constexpr float kCellGap = 16.0f;
constexpr float kCellPad = 16.0f;
constexpr float kMarbleSize = 190.0f;
constexpr float kLockSize = 72.0f;
constexpr kiln::UiPlateStyle kCellStyle = plate_style({
    .slate = {0.035f, 0.040f, 0.046f, 0.85f}, .radius = 12.0f, .frame = 0.0f, .shadow = 0.0f});
constexpr kiln::UiPlateStyle kCellChosenStyle = plate_style({
    .slate = {0.62f, 0.36f, 0.11f, 0.38f}, .radius = 12.0f, .frame = 0.0f, .shadow = 0.0f});
constexpr kiln::UiPlateStyle kCellInPlayStyle = plate_style({
    .slate = {0.0f, 0.0f, 0.0f, 0.0f}, .wood = {0.95f, 0.55f, 0.16f, 1.0f}, .radius = 12.0f, .frame = 4.0f, .shadow = 0.0f});
constexpr glm::vec4 kLockedTint{0.10f, 0.11f, 0.13f, 1.0f};
constexpr std::string_view kTutorialLabel = "Tutorial";
constexpr std::array kTabs{Menu::Screen::Courses, Menu::Screen::Random, Menu::Screen::Saved};
constexpr std::array<std::string_view, kDots> kDifficultyLabels{"Very easy", "Easy", "Intermediate", "Expert", "Insane"};
constexpr std::array<std::string_view, kTabs.size()> kTabNames{"Courses", "Random", "Saved"};

// What random courses are made of, and the difficulty from which each comes (kContents in course_generator.cpp).
struct Contents {
    std::uint8_t from;
    std::string_view text;
};
constexpr std::array kRandomContents{
    Contents{.from = 1, .text = "Slopes, bridges, gates and forks"},
    Contents{.from = 2, .text = "Gaps, shuttles and steel pegs"},
    Contents{.from = 3, .text = "Lifts, ferries and spinners"},
    Contents{.from = 4, .text = "More gaps and shuttles, on narrower track"},
    Contents{.from = 5, .text = "More of everything, and faster"},
};
constexpr glm::vec4 kDimColor{0.0f, 0.0f, 0.0f, 0.40f};
constexpr glm::vec4 kTextColor{0.72f, 0.71f, 0.67f, 1.0f};
constexpr glm::vec4 kSelectedColor{0.95f, 0.93f, 0.88f, 1.0f};
constexpr kiln::UiPlateStyle kSelectedStyle = plate_style({
    .slate = {0.62f, 0.36f, 0.11f, 0.38f}, .radius = 7.0f, .frame = 0.0f, .shadow = 0.0f}); // brass over the slate
constexpr kiln::UiPlateStyle kHoverStyle = plate_style({
    .slate = {0.62f, 0.36f, 0.11f, 0.10f}, .radius = 7.0f, .frame = 0.0f, .shadow = 0.0f}); // fainter: under the mouse
constexpr kiln::UiPlateStyle kHintStyle = plate_style({.radius = 9.0f, .frame = 0.0f, .shadow = 0.0f});
constexpr glm::vec4 kPlayingColor{0.95f, 0.66f, 0.26f, 1.0f}; // the course being played, headings and keys: amber
constexpr glm::vec4 kDotColor{0.80f, 0.58f, 0.28f, 1.0f};
constexpr glm::vec4 kEmptyDotColor{0.12f, 0.125f, 0.13f, 1.0f};
constexpr glm::vec4 kErrorColor{0.85f, 0.35f, 0.30f, 1.0f};
constexpr glm::vec4 kLockedColor{0.45f, 0.45f, 0.44f, 0.55f};
constexpr glm::vec4 kSeparatorColor{0.62f, 0.46f, 0.24f, 0.45f};

// A course's 1-5 rating as so many of five dots.
void draw_difficulty(kiln::Ui& ui, float x, float centre_y, std::uint8_t difficulty, float alpha)
{
    for (int i = 0; i < kDots; ++i) {
        glm::vec4 color = std::cmp_less(i, difficulty) ? kDotColor : kEmptyDotColor;
        color.a *= alpha;
        ui.plate(x + (static_cast<float>(i) * (kDotSize + kDotGap)), centre_y - (kDotSize * 0.5f), kDotSize, kDotSize,
                 plate_style({.slate = color, .radius = kDotSize * 0.5f, .frame = 0.0f, .shadow = 0.0f}));
    }
}

// The medal of a course's best (none while locked).
Medal course_medal(const MenuCourse& menu_course, std::size_t index, const Progress& progress) noexcept
{
    const std::optional<double>& best = progress.course(index).best_seconds;
    return progress.unlocked(index) && best && menu_course.medals ? medal_for(*best, *menu_course.medals) : Medal::None;
}

// How many of a course's stars were taken, of those it has now.
std::uint32_t stars_taken(const MenuCourse& menu_course, std::size_t index, const Progress& progress) noexcept
{
    const std::uint32_t there = menu_course.stars >= 32 ? ~0U : (1U << menu_course.stars) - 1U;
    return static_cast<std::uint32_t>(std::popcount(progress.course(index).stars & there));
}

std::optional<std::size_t> tab_of(Menu::Screen screen) noexcept
{
    const auto at = std::ranges::find(kTabs, screen);
    return at != kTabs.end() ? std::optional{static_cast<std::size_t>(at - kTabs.begin())} : std::nullopt;
}

// A short text formatted into its own storage: a steady menu frame allocates nothing.
struct SmallText {
    std::array<char, 24> data{};
    std::size_t length = 0;
    [[nodiscard]] std::string_view view() const noexcept { return {data.data(), length}; }
};

SmallText seconds_text(double seconds)
{
    SmallText text;
    const auto end = std::format_to_n(text.data.data(), static_cast<std::ptrdiff_t>(text.data.size()), "{:.2f} s", seconds);
    text.length = std::min(static_cast<std::size_t>(end.size), text.data.size());
    return text;
}

SmallText stars_text(std::uint32_t taken, std::uint32_t total)
{
    SmallText text;
    const auto end =
        std::format_to_n(text.data.data(), static_cast<std::ptrdiff_t>(text.data.size()), "{}/{}", taken, total);
    text.length = std::min(static_cast<std::size_t>(end.size), text.data.size());
    return text;
}

// A course's name as a heading; the heading font has only ASCII, so any other name takes the text font.
void draw_name(kiln::Ui& ui, float x, float y, std::string_view name)
{
    using TextSize = kiln::Ui::TextSize;
    const bool ascii = std::ranges::all_of(name, [](char c) { return c >= ' ' && c <= '~'; });
    ui.text(x, ascii ? y : y + ((ui.line_height(TextSize::Medium) - ui.line_height()) * 0.5f), name, kSelectedColor,
            kiln::Ui::Align::Left, ascii ? TextSize::Medium : TextSize::Normal);
}

constexpr float kDotsWidth = (static_cast<float>(kDots) * (kDotSize + kDotGap)) - kDotGap;

// "expert" and its dots, ending at `right`.
void draw_rating(kiln::Ui& ui, float right, float y, std::uint8_t difficulty)
{
    const float middle = y + (ui.line_height(kiln::Ui::TextSize::Medium) * 0.5f);
    draw_difficulty(ui, right - kDotsWidth, middle, difficulty, 1.0f);
    ui.text(right - kDotsWidth - kMedalGap, middle - (ui.line_height() * 0.5f), difficulty_name(difficulty), kTextColor,
            kiln::Ui::Align::Right);
}

// What a random course of `difficulty` can bring, each line lit from the difficulty that adds it.
void draw_contents(kiln::Ui& ui, float x, float y, std::uint8_t difficulty)
{
    for (const Contents& contents : kRandomContents) {
        const bool lit = difficulty >= contents.from;
        const float line = ui.line_height();
        ui.plate(x, y + ((line - kDotSize) * 0.5f), kDotSize, kDotSize,
                 plate_style({.slate = lit ? kDotColor : kEmptyDotColor, .radius = kDotSize * 0.5f, .frame = 0.0f, .shadow = 0.0f}));
        ui.text(x + kDotSize + kMedalGap, y, contents.text, lit ? kTextColor : kLockedColor);
        y += line + kRowGap;
    }
}

} // namespace

// An entry as drawn: a name, then a course's difficulty, its best time or a setting's value, and a medal.
struct Menu::Row {
    std::string_view label;
    std::optional<std::uint32_t> icon; // before the label
    std::string_view value; // or `seconds`
    std::optional<double> seconds;
    std::optional<std::uint8_t> difficulty;
    Medal medal = Medal::None;
    std::uint32_t stars = 0; // of them, `stars_taken`; 0: none shown
    std::uint32_t stars_taken = 0;
    bool playing = false;
    bool locked = false;
    bool group_end = false;
};

void Menu::show(Screen screen) noexcept
{
    if (!open_) {
        slide_ = {.elapsed = 0.0f, .y = kSlide};
    } else if (screen != screen_) {
        const bool tabs = tab_of(screen_) && tab_of(screen);
        slide_ = {.elapsed = 0.0f, .x = screen > screen_ ? kSlide : -kSlide, .under_tabs = tabs};
    }
    screen_ = screen;
    asking_ = false;
    fresh_ = true;
    glide_.placed = false;
    forget_areas(); // the mouse finds nothing until this screen is drawn
}

void Menu::Slide::apply(kiln::Ui& ui) const noexcept
{
    const float left = 1.0f - std::min(elapsed / kSeconds, 1.0f);
    const float away = left * left * left; // fast at first, then settling
    ui.set_opacity(1.0f - away);
    ui.set_offset(x * away, y * away);
}

void Menu::draw_highlight(kiln::Ui& ui, const View& view, const Glide& place, const kiln::UiPlateStyle& style)
{
    // Under the mouse it is there at once: trailing the pointer felt sluggish (playtest 2026-12-24).
    const float share = view.dt && glide_.placed && !pointer_ ? 1.0f - std::exp(-std::min(*view.dt, kLongestStep) * kGlideRate) : 1.0f;
    Glide next{.x = std::lerp(glide_.x, place.x, share),
               .y = std::lerp(glide_.y, place.y, share),
               .width = std::lerp(glide_.width, place.width, share),
               .height = std::lerp(glide_.height, place.height, share),
               .placed = true};
    next.moving = std::abs(next.x - place.x) + std::abs(next.y - place.y) + std::abs(next.width - place.width) +
                      std::abs(next.height - place.height) >
                  ui.pixel() * 0.25f;
    if (!next.moving) {
        next = place;
        next.placed = true;
    }
    glide_ = next;
    ui.plate(glide_.x, glide_.y, glide_.width, glide_.height, style);
}

void Menu::enter_courses(std::optional<std::size_t> current) noexcept
{
    selected_[index(Screen::Random)] = std::clamp<std::size_t>(generated_.difficulty, 1, kDots) - 1;
    if (current) {
        selected_[index(Screen::Courses)] = *current + 1; // under the tutorial
        enter(Screen::Courses);
    } else if (generated_.playing) {
        selected_[index(Screen::Saved)] = *generated_.playing;
        enter(Screen::Saved);
    } else {
        enter(generated_.save != MenuGenerated::Save::Nothing ? Screen::Random : Screen::Courses);
    }
}

void Menu::change_tab(int delta) noexcept
{
    if (const std::optional<std::size_t> tab = tab_of(screen_)) {
        enter(kTabs[(*tab + (delta > 0 ? 1 : kTabs.size() - 1)) % kTabs.size()]);
    }
}

void Menu::back() noexcept
{
    if (asking_) {
        asking_ = false;
    } else if (screen_ == Screen::Main) {
        close();
    } else {
        enter(Screen::Main);
    }
}

std::size_t Menu::entry_count(std::size_t courses) const noexcept
{
    switch (screen_) {
    case Screen::Courses:
        return courses + 1; // the tutorial first
    case Screen::Random:
        return std::size_t{kDots} + 1;
    case Screen::Saved:
        return generated_.saved.size();
    case Screen::Marbles:
        return marbles_.size();
    case Screen::Controls:
        return 0; // nothing to choose
    case Screen::Settings:
        return 3;
    default:
        return 7;
    }
}

Menu::Kind Menu::kind_of(std::size_t entry, std::size_t courses) const noexcept
{
    static constexpr std::array kMain{Kind::Resume, Kind::Restart, Kind::Courses,
                                      Kind::Marbles, Kind::Controls, Kind::Settings, Kind::Quit};
    if (entry >= entry_count(courses)) {
        return Kind::None;
    }
    switch (screen_) {
    case Screen::Courses:
        return entry == 0 ? Kind::Tutorial : Kind::Course;
    case Screen::Random:
        return entry < std::size_t{kDots} ? Kind::Random : Kind::Save;
    case Screen::Saved:
        return Kind::Saved;
    case Screen::Marbles:
        return Kind::Marble;
    case Screen::Settings:
        return entry == 0 ? Kind::Ghost : entry == 1 ? Kind::Rumble : Kind::Animations;
    default:
        return kMain[entry];
    }
}

bool Menu::selectable(std::size_t entry, std::size_t courses) const noexcept
{
    const Kind kind = kind_of(entry, courses);
    return kind != Kind::None && (kind != Kind::Save || generated_.save == MenuGenerated::Save::Possible);
}

void Menu::move(int delta, std::size_t courses) noexcept
{
    asking_ = false;
    if (screen_ == Screen::Marbles) {
        select((selected() + marbles_.size() + (delta > 0 ? kMarbleColumns : 0) - (delta > 0 ? 0 : kMarbleColumns)) %
               marbles_.size());
        return;
    }
    const int count = static_cast<int>(entry_count(courses));
    int next = static_cast<int>(selected());
    for (int step = 0; step < count; ++step) {
        next = (next + delta) % count;
        if (next < 0) {
            next += count;
        }
        if (selectable(static_cast<std::size_t>(next), courses)) {
            select(static_cast<std::size_t>(next));
            return;
        }
    }
}

void Menu::move_sideways(int delta) noexcept
{
    if (screen_ == Screen::Marbles) {
        select((selected() + (delta > 0 ? 1 : marbles_.size() - 1)) % marbles_.size());
    } else {
        change_tab(delta);
    }
}

void Menu::ask_delete() noexcept
{
    asking_ = screen_ == Screen::Saved && selected() < generated_.saved.size();
    delete_area_ = keep_area_ = {}; // a click meant for the old button can't say yes: drawn again first
}

bool Menu::select_at(float x, float y, std::size_t courses) noexcept
{
    for (std::size_t i = 0; i < rows_drawn_; ++i) {
        if (row_areas_[i].holds(x, y)) {
            const std::size_t entry = first_row_ + i;
            if (!selectable(entry, courses)) {
                return false;
            }
            asking_ = false; // a click on the list never says yes
            select(entry);
            return true;
        }
    }
    return false;
}

Menu::Kind Menu::click_at(float x, float y) noexcept
{
    for (std::size_t i = 0; i < kTabs.size(); ++i) {
        if (tab_areas_[i].holds(x, y)) {
            if (kTabs[i] != screen_) {
                enter(kTabs[i]);
            }
            return Kind::None;
        }
    }
    if (back_area_.holds(x, y)) {
        enter(Screen::Main);
        return Kind::None;
    }
    if (keep_area_.holds(x, y)) {
        asking_ = false;
    } else if (delete_area_.holds(x, y)) {
        if (asking_) {
            return Kind::Delete;
        }
        ask_delete();
    } else {
        return Kind::None;
    }
    delete_area_ = keep_area_ = {}; // the buttons change places: drawn again before another click counts
    return Kind::None;
}

Menu::Choice Menu::activate(std::size_t courses, const Progress& progress) const noexcept
{
    const std::size_t entry = selected();
    const Kind kind = kind_of(entry, courses);
    if (!selectable(entry, courses) || (kind == Kind::Course && !progress.unlocked(entry - 1)) ||
        (kind == Kind::Marble && !marbles_[entry].unlocked)) {
        return {};
    }
    return {.kind = asking_ ? Kind::Delete : kind, .index = kind == Kind::Course ? entry - 1 : entry};
}

Menu::Row Menu::make_row(std::size_t entry, const View& view) const
{
    switch (kind_of(entry, view.courses.size())) {
    case Kind::Resume:
        return {.label = "Resume", .icon = kResumeIcon};
    case Kind::Restart:
        return {.label = "Restart", .icon = kRestartIcon, .group_end = true};
    case Kind::Courses:
        return {.label = "Courses", .icon = kCoursesIcon};
    case Kind::Marbles:
        return {.label = "Marbles", .icon = kMarblesIcon};
    case Kind::Controls:
        return {.label = "Controls", .icon = kControlsIcon};
    case Kind::Settings:
        return {.label = "Settings", .icon = kSettingsIcon, .group_end = true};
    case Kind::Quit:
        return {.label = "Quit", .icon = kQuitIcon};
    case Kind::Course: {
        const std::size_t course = entry - 1;
        const bool locked = !view.progress.unlocked(course);
        return {.label = view.courses[course].name,
                .seconds = locked ? std::nullopt : view.progress.course(course).best_seconds,
                .medal = course_medal(view.courses[course], course, view.progress),
                .stars = locked ? 0 : view.courses[course].stars,
                .stars_taken = stars_taken(view.courses[course], course, view.progress),
                .playing = view.current == course,
                .locked = locked};
    }
    case Kind::Random: {
        const auto difficulty = static_cast<std::uint8_t>(entry + 1);
        return {.label = kDifficultyLabels[entry], .difficulty = difficulty, .group_end = difficulty == kDots};
    }
    case Kind::Save:
        return {.label = generated_.save == MenuGenerated::Save::Done ? "This course is saved" : "Save this course",
                .locked = generated_.save != MenuGenerated::Save::Possible};
    case Kind::Saved:
        return {.label = generated_.saved[entry].name,
                .difficulty = generated_.saved[entry].difficulty,
                .playing = generated_.playing == entry};
    case Kind::Tutorial:
        return {.label = kTutorialLabel, .playing = view.tutorial, .group_end = true};
    case Kind::Ghost:
        return {.label = "Ghost", .value = view.ghost ? "on" : "off"};
    case Kind::Rumble:
        return {.label = "Rumble", .value = view.rumble ? "on" : "off"};
    case Kind::Animations:
        return {.label = "Animations", .value = view.animations ? "on" : "off"};
    case Kind::Marble: // drawn as a grid (draw_marbles())
    case Kind::Delete:
    case Kind::None:
        break;
    }
    return {};
}

float Menu::draw_rows(kiln::Ui& ui, std::span<const Row> rows, std::size_t first, float left, float right, float y,
                      const View& view)
{
    const float line = ui.line_height();
    const float pixels = 1.0f / ui.pixel();
    const bool medals = std::ranges::any_of(rows, [](const Row& row) { return row.medal != Medal::None; });
    const float value_right = right - (medals ? kMedalGap + line : 0.0f);
    first_row_ = first;
    rows_drawn_ = rows.size();
    // Under every entry's words, since it passes over the ones between.
    float highlight_y = y;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (first + i == selected()) {
            draw_highlight(ui, view,
                           {.x = left - kBleed, .y = highlight_y - 3.0f, .width = right - left + (2.0f * kBleed), .height = line + 6.0f},
                           kSelectedStyle);
        }
        highlight_y += line + kRowGap + (rows[i].group_end ? kSectionGap - kRowGap : 0.0f);
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Row& row = rows[i];
        const bool chosen = first + i == selected();
        // The mouse finds an entry anywhere across the highlight, and between two at their halfway line.
        row_areas_[i] = {.left = (left - kBleed) * pixels,
                         .top = (y - (kRowGap * 0.5f)) * pixels,
                         .right = (right + kBleed) * pixels,
                         .bottom = (y + line + (kRowGap * 0.5f)) * pixels};
        float label_x = left;
        if (row.icon) {
            const float size = line * kIconShare;
            ui.icon(left, y + ((line - size) * 0.5f), size, *row.icon);
            label_x += size + kIconGap;
        }
        ui.text(label_x, y, row.label,
                row.locked    ? (chosen ? kTextColor : kLockedColor)
                : row.playing ? kPlayingColor
                : chosen      ? kSelectedColor
                              : kTextColor);
        if (row.difficulty) {
            draw_difficulty(ui, right - kDotsWidth, y + (line * 0.5f), *row.difficulty, 1.0f);
        }
        const SmallText seconds = row.seconds ? seconds_text(*row.seconds) : SmallText{};
        ui.text(value_right, y, row.seconds ? seconds.view() : row.value, chosen ? kSelectedColor : kTextColor,
                kiln::Ui::Align::Right);
        if (row.stars > 0) { // in a column of its own, left of the longest time
            const SmallText stars = stars_text(row.stars_taken, row.stars);
            const float stars_right = value_right - ui.text_width("000.00 s") - kMedalGap;
            ui.text(stars_right, y, stars.view(), chosen ? kSelectedColor : kTextColor, kiln::Ui::Align::Right);
            ui.icon(stars_right - ui.text_width("0/0") - (kMedalGap * 0.5f) - line, y, line, kStarIcon);
        }
        if (const std::optional<std::uint32_t> disc = medal_disc_icon(row.medal)) {
            ui.icon(right - line, y, line, *disc);
        }
        y += line + kRowGap;
        if (row.group_end) {
            // At least one physical pixel, so a short window doesn't lose the line between pixel centres.
            const float thickness = std::max(kSeparatorThickness, ui.pixel());
            ui.panel(left, y - kRowGap + ((kSectionGap - thickness) * 0.5f), right - left, thickness, kSeparatorColor);
            y += kSectionGap - kRowGap;
        }
    }
    return y;
}

void Menu::draw_small(kiln::Ui& ui, const View& view)
{
    using TextSize = kiln::Ui::TextSize;
    const float line = ui.line_height();
    std::array<Row, kMaxRows> list{};
    const std::span rows = std::span{list}.first(entry_count(view.courses.size()));
    float labels = 0.0f;
    float values = 0.0f;
    float separators = 0.0f;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        rows[i] = make_row(i, view);
        labels = std::max(labels, ui.text_width(rows[i].label) + (rows[i].icon ? (line * kIconShare) + kIconGap : 0.0f));
        values = std::max(values, ui.text_width(rows[i].value));
        separators += rows[i].group_end ? kSectionGap - kRowGap : 0.0f;
    }
    // The main screen is headed by the game's name in wood, the others by what they are.
    const bool main = screen_ == Screen::Main;
    constexpr std::string_view kHeading = "Settings";
    const float content = std::max({kMinContentWidth, labels + (values > 0.0f ? kColumnGap + values : 0.0f),
                                    main ? ui.text_width(kTitle, TextSize::Title) : ui.text_width(kHeading, TextSize::Medium),
                                    ui.text_width(error_)});
    const float width = content + (2.0f * kPadX);
    // The title's line box has room for ascenders and descenders that "taw" doesn't use: its letters take less.
    const float title_line = ui.line_height(TextSize::Title);
    const float title_height = main ? title_line * kTitleShare : ui.line_height(TextSize::Medium);
    const float height = (2.0f * kPadY) + title_height + kTitleGap +
                         (static_cast<float>(rows.size()) * (line + kRowGap)) - kRowGap + separators +
                         (error_.empty() ? 0.0f : kErrorGap + line);
    const float x = (ui.width_units() - width) * 0.5f;
    const float y = (kiln::Ui::kHeightUnits - height) * 0.5f;
    ui.plate(x, y, width, height, kWindowStyle);
    if (main) {
        ui.relief_text(x + (width * 0.5f), y + kPadY - (title_line * kTitleRise), kTitle, kTitleStyle,
                       kiln::Ui::Align::Center);
    } else {
        draw_back(ui, x + kPadX - kBleed, y + kPadY - 4.0f);
        ui.text(x + (width * 0.5f), y + kPadY, kHeading, kPlayingColor, kiln::Ui::Align::Center, TextSize::Medium);
    }
    const float end =
        draw_rows(ui, rows, 0, x + kPadX, x + width - kPadX, y + kPadY + title_height + kTitleGap, view);
    ui.text(x + kPadX, end - kRowGap + kErrorGap, error_, kErrorColor);
}

void Menu::draw_marbles(kiln::Ui& ui, const View& view)
{
    using TextSize = kiln::Ui::TextSize;
    const float line = ui.line_height();
    const float medium = ui.line_height(TextSize::Medium);
    const std::size_t row_count = (marbles_.size() + kMarbleColumns - 1) / kMarbleColumns;
    const auto rows = static_cast<float>(row_count);
    constexpr auto kColumns = static_cast<float>(kMarbleColumns);
    // Smaller cells in a window too narrow for the whole grid.
    const float room = ui.width_units() - (2.0f * (kWideMargin + kPadX)) - ((kColumns - 1.0f) * kCellGap);
    const float cell_width = std::clamp(room / kColumns, kLeastCellWidth, kCellWidth);
    const float ball = kMarbleSize * (cell_width / kCellWidth);
    const float lock = kLockSize * (cell_width / kCellWidth);
    const float cell_height = (2.0f * kCellPad) + ball + kRowGap + line;
    const float width = (kColumns * cell_width) + ((kColumns - 1.0f) * kCellGap) + (2.0f * kPadX);
    const float height =
        (2.0f * kPadY) + medium + kTitleGap + (rows * cell_height) + ((rows - 1.0f) * kCellGap);
    const float x = (ui.width_units() - width) * 0.5f;
    const float y = ((kiln::Ui::kHeightUnits - height) * 0.5f) - kWideRise;
    ui.plate(x, y, width, height, kWindowStyle);
    draw_back(ui, x + kPadX - kBleed, y + kPadY - 4.0f);
    ui.text(x + (width * 0.5f), y + kPadY, "Marbles", kPlayingColor, kiln::Ui::Align::Center, TextSize::Medium);

    const float pixels = 1.0f / ui.pixel();
    first_row_ = 0;
    rows_drawn_ = marbles_.size();
    const auto cell = [&](std::size_t i) {
        const std::size_t row = i / kMarbleColumns;
        return Glide{.x = x + kPadX + (static_cast<float>(i % kMarbleColumns) * (cell_width + kCellGap)),
                     .y = y + kPadY + medium + kTitleGap + (static_cast<float>(row) * (cell_height + kCellGap)),
                     .width = cell_width,
                     .height = cell_height};
    };
    for (std::size_t i = 0; i < marbles_.size(); ++i) {
        ui.plate(cell(i).x, cell(i).y, cell_width, cell_height, kCellStyle);
    }
    draw_highlight(ui, view, cell(selected()), kCellChosenStyle);
    for (std::size_t i = 0; i < marbles_.size(); ++i) {
        const float cell_x = cell(i).x;
        const float cell_y = cell(i).y;
        const float centre = cell_x + (cell_width * 0.5f);
        const float ball_y = cell_y + kCellPad;
        const bool chosen = i == selected();
        const bool in_play = view.marble == i;
        const bool locked = !marbles_[i].unlocked;
        row_areas_[i] = {.left = cell_x * pixels,
                         .top = cell_y * pixels,
                         .right = (cell_x + cell_width) * pixels,
                         .bottom = (cell_y + cell_height) * pixels};
        if (in_play) {
            ui.plate(cell_x, cell_y, cell_width, cell_height, kCellInPlayStyle);
        }
        ui.icon(centre - (ball * 0.5f), ball_y, ball, kFirstMarbleIcon + static_cast<std::uint32_t>(i),
                locked ? 0.22f : 1.0f);
        ui.text(centre, ball_y + ball + kRowGap, kNamedMarbles[i].name,
                in_play  ? kPlayingColor
                : locked ? (chosen ? kTextColor : kLockedColor)
                : chosen ? kSelectedColor
                         : kTextColor,
                kiln::Ui::Align::Center);
        const auto badge = [&](std::string_view text, const glm::vec4& color) { // over the ball's lower edge
            const float badge_width = ui.text_width(text) + (2.0f * kMedalGap);
            const float badge_y = ball_y + ball - line - 10.0f;
            ui.plate(centre - (badge_width * 0.5f), badge_y - 4.0f, badge_width, line + 8.0f, kHintStyle);
            ui.text(centre, badge_y, text, color, kiln::Ui::Align::Center);
        };
        if (locked) {
            ui.icon(centre - (lock * 0.5f), ball_y + ((ball - lock) * 0.38f), lock, kLockIcon);
            if (!marbles_[i].needs.empty()) {
                badge(marbles_[i].needs, kTextColor);
            }
        } else if (in_play) {
            badge("Selected", kPlayingColor);
        }
    }
}

void Menu::draw_controls(kiln::Ui& ui, const View& view)
{
    using TextSize = kiln::Ui::TextSize;
    // As bound in TawGame's constructor; F11 and F12 have no button.
    struct Control {
        std::string_view does;
        std::string_view keys;
        std::string_view pad;
        bool group_end = false;
    };
    const std::array controls{
        Control{.does = "Roll", .keys = "W A S D", .pad = "Left stick, D-pad"},
        Control{.does = "Jump", .keys = "Space", .pad = view.pad.jump},
        Control{.does = "Turn and tilt the camera", .keys = "Arrow keys, mouse", .pad = "Right stick"},
        Control{.does = "Camera back to the course", .keys = "C", .pad = "Click the right stick", .group_end = true},
        Control{.does = "Restart", .keys = "R", .pad = view.pad.restart},
        Control{.does = "Next course, after the finish", .keys = "Enter", .pad = view.pad.next},
        Control{.does = "New random course, while on one", .keys = "N", .pad = "Back or View"},
        Control{.does = "Menu", .keys = "Esc", .pad = view.pad.menu, .group_end = true},
        Control{.does = "Fullscreen", .keys = "F11", .pad = "-"},
        Control{.does = "Screenshot", .keys = "F12", .pad = "-"},
    };
    constexpr std::string_view kKeysHeading = "Keyboard and mouse";
    constexpr std::string_view kPadHeading = "Controller";
    const float line = ui.line_height();
    const float medium = ui.line_height(TextSize::Medium);
    float does_width = 0.0f;
    float keys_width = ui.text_width(kKeysHeading);
    float pad_width = ui.text_width(kPadHeading);
    float rows_height = line + kRowGap; // the headings
    for (const Control& control : controls) {
        does_width = std::max(does_width, ui.text_width(control.does));
        keys_width = std::max(keys_width, ui.text_width(control.keys));
        pad_width = std::max(pad_width, ui.text_width(control.pad));
        rows_height += line + (control.group_end ? kSectionGap : kRowGap);
    }
    // A window too narrow for both shows the device in use.
    const float both = does_width + keys_width + pad_width + (2.0f * kColumnGap) + (2.0f * kPadX);
    const bool wide = both <= ui.width_units() - (2.0f * kWideMargin);
    const bool pad_only = !wide && view.keys.jump == view.pad.jump;
    const float width = wide ? both : both - kColumnGap - (pad_only ? keys_width : pad_width);
    const float height = (2.0f * kPadY) + medium + kTitleGap + rows_height - kRowGap;
    const float x = (ui.width_units() - width) * 0.5f;
    float y = ((kiln::Ui::kHeightUnits - height) * 0.5f) - kWideRise;
    ui.plate(x, y, width, height, kWindowStyle);
    draw_back(ui, x + kPadX - kBleed, y + kPadY - 4.0f);
    ui.text(x + (width * 0.5f), y + kPadY, "Controls", kPlayingColor, kiln::Ui::Align::Center, TextSize::Medium);
    y += kPadY + medium + kTitleGap;

    const float left = x + kPadX;
    const float keys_x = left + does_width + kColumnGap;
    const float pad_x = wide ? keys_x + keys_width + kColumnGap : keys_x;
    const auto row = [&](std::string_view does, std::string_view keys, std::string_view pad, const glm::vec4& color) {
        ui.text(left, y, does, kTextColor);
        if (!pad_only) {
            ui.text(keys_x, y, keys, color);
        }
        if (wide || pad_only) {
            ui.text(pad_x, y, pad, color);
        }
        y += line + kRowGap;
    };
    row({}, kKeysHeading, kPadHeading, kPlayingColor);
    for (const Control& control : controls) {
        row(control.does, control.keys, control.pad, kSelectedColor);
        if (control.group_end) {
            const float thickness = std::max(kSeparatorThickness, ui.pixel());
            ui.panel(left, y - kRowGap + ((kSectionGap - thickness) * 0.5f), width - (2.0f * kPadX), thickness, kSeparatorColor);
            y += kSectionGap - kRowGap;
        }
    }
}

void Menu::draw_courses(kiln::Ui& ui, const View& view)
{
    using TextSize = kiln::Ui::TextSize;
    const float line = ui.line_height();
    const float medium = ui.line_height(TextSize::Medium);
    const float width = std::min(kWideWidth, ui.width_units() - (2.0f * kWideMargin));
    const float detail = width - (2.0f * kPadX) - kListWidth - kListGap;
    const float picture = std::max(detail, kLeastDetail) / kPictureAspect;
    const float body = picture + kDetailGap + medium + kRowGap + line; // the same on every tab
    const float height =
        (2.0f * kPadY) + medium + kTitleGap + body + (error_.empty() ? 0.0f : kErrorGap + line);
    const float x = (ui.width_units() - width) * 0.5f;
    const float y = std::max(((kiln::Ui::kHeightUnits - height) * 0.5f) - kWideRise, 0.0f);
    ui.plate(x, y, width, height, kWindowStyle);

    const float pixels = 1.0f / ui.pixel();
    draw_back(ui, x + kPadX - kBleed, y + kPadY - 4.0f);
    float tab_x = x + kPadX - kBleed + medium + 8.0f + kTabPad + kBackGap;
    for (std::size_t i = 0; i < kTabs.size(); ++i) {
        const float tab_width = ui.text_width(kTabNames[i], TextSize::Medium);
        const bool shown = kTabs[i] == screen_;
        if (shown) {
            ui.plate(tab_x - kTabPad, y + kPadY - 4.0f, tab_width + (2.0f * kTabPad), medium + 8.0f, kSelectedStyle);
        }
        tab_areas_[i] = {.left = (tab_x - kTabPad) * pixels,
                         .top = (y + kPadY - 4.0f) * pixels,
                         .right = (tab_x + tab_width + kTabPad) * pixels,
                         .bottom = (y + kPadY + medium + 4.0f) * pixels};
        if (!shown && pointed_at(tab_areas_[i])) {
            ui.plate(tab_x - kTabPad, y + kPadY - 4.0f, tab_width + (2.0f * kTabPad), medium + 8.0f, kHoverStyle);
        }
        ui.text(tab_x, y + kPadY, kTabNames[i],
                shown                         ? kPlayingColor
                : pointed_at(tab_areas_[i]) ? kSelectedColor
                                              : kTextColor,
                kiln::Ui::Align::Left, TextSize::Medium);
        tab_x += tab_width + kTabGap;
    }

    // All the stars taken so far, at the tabs' other end.
    std::uint32_t stars = 0;
    std::uint32_t taken = 0;
    for (std::size_t i = 0; i < std::min(view.courses.size(), Progress::kCourses); ++i) {
        stars += view.courses[i].stars;
        taken += stars_taken(view.courses[i], i, view.progress);
    }
    const SmallText total = stars_text(taken, stars);
    const float total_right = x + width - kPadX;
    const float star_x = total_right - ui.text_width(total.view(), TextSize::Medium) - kMedalGap - medium;
    if (stars > 0 && star_x >= tab_x) { // a narrow window has no room beside the tabs
        ui.text(total_right, y + kPadY, total.view(), kSelectedColor, kiln::Ui::Align::Right, TextSize::Medium);
        ui.icon(star_x, y + kPadY, medium, kStarIcon);
    }

    const float top = y + kPadY + medium + kTitleGap;
    const float left = x + kPadX;
    if (slide_.under_tabs) {
        slide_.apply(ui);
    }
    const float list_right = detail >= kLeastDetail ? left + kListWidth : x + width - kPadX;
    // As many as fit; the list scrolls to keep the entry before and after the selected one in sight.
    const std::size_t count = entry_count(view.courses.size());
    const auto fit = static_cast<std::size_t>(std::max((body - kSectionGap) / (line + kRowGap), 3.0f));
    const std::size_t shown = std::min({count, fit, kMaxRows});
    std::size_t first = std::min(first_row_, count - shown);
    if (selected() < first + 1) {
        first = std::max<std::size_t>(selected(), 1) - 1;
    } else if (selected() + 2 > first + shown) {
        first = std::min(selected() + 2 - shown, count - shown);
    }
    std::array<Row, kMaxRows> list{};
    for (std::size_t i = 0; i < shown; ++i) {
        list[i] = make_row(first + i, view);
    }
    draw_rows(ui, std::span{list}.first(shown), first, left, list_right, top, view);
    if (count == 0) {
        ui.text(left, top, "No saved courses yet", kLockedColor);
    }
    if (shown < count) { // where in the list this is
        const float track = static_cast<float>(shown) * (line + kRowGap);
        const float share = track / static_cast<float>(count);
        ui.panel(list_right + kBleed + 6.0f, top + (static_cast<float>(first) * share), 4.0f,
                 static_cast<float>(shown) * share, kSeparatorColor);
    }
    if (detail >= kLeastDetail) {
        const float detail_x = list_right + kListGap;
        if (screen_ == Screen::Courses) {
            draw_shipped(ui, view, detail_x, top, detail);
        } else if (screen_ == Screen::Saved) {
            draw_saved(ui, detail_x, top, detail);
        } else {
            const auto difficulty = static_cast<std::uint8_t>(selected() < std::size_t{kDots} ? selected() + 1
                                                                                             : generated_.difficulty);
            const bool saving = kind_of(selected(), view.courses.size()) == Kind::Save;
            draw_name(ui, detail_x, top, saving ? "The course being played" : "A new course every time");
            draw_rating(ui, detail_x + detail, top, difficulty);
            draw_contents(ui, detail_x, top + medium + kDetailGap, difficulty);
        }
    }
    ui.text(left, top + body + kErrorGap, error_, kErrorColor);
}

void Menu::draw_shipped(kiln::Ui& ui, const View& view, float x, float y, float width) const
{
    using TextSize = kiln::Ui::TextSize;
    const float line = ui.line_height();
    const float medium = ui.line_height(TextSize::Medium);
    const float height = width / kPictureAspect;
    if (selected() == 0) {
        ui.image(x, y, width, height, kTutorialPicture, kPictureRadius);
        draw_name(ui, x, y + height + kDetailGap, kTutorialLabel);
        ui.text(x, y + height + kDetailGap + medium + kRowGap, "Rolling, the camera and the jump", kTextColor);
        return;
    }
    const std::size_t course = selected() - 1;
    if (course >= view.courses.size()) {
        return;
    }
    const MenuCourse& shown = view.courses[course];
    const bool locked = !view.progress.unlocked(course);
    ui.image(x, y, width, height, static_cast<std::uint32_t>(course), kPictureRadius, locked ? kLockedTint : glm::vec4{1.0f});
    if (locked && course > 0) {
        // "Finish Full Tilt first", in the middle of the darkened picture.
        const std::array<std::string_view, 3> words{"Finish ", view.courses[course - 1].name, " first"};
        float words_width = 0.0f;
        for (const std::string_view word : words) {
            words_width += ui.text_width(word);
        }
        float word_x = x + ((width - words_width) * 0.5f);
        ui.plate(word_x - kButtonPad, y + ((height - line) * 0.5f) - 10.0f, words_width + (2.0f * kButtonPad), line + 20.0f,
                 kHintStyle);
        for (std::size_t i = 0; i < words.size(); ++i) {
            ui.text(word_x, y + ((height - line) * 0.5f), words[i], i == 1 ? kPlayingColor : kSelectedColor);
            word_x += ui.text_width(words[i]);
        }
    }
    y += height + kDetailGap;
    draw_name(ui, x, y, shown.name);
    if (shown.difficulty) {
        draw_rating(ui, x + width, y, *shown.difficulty);
    }
    y += medium + kRowGap;
    if (locked) {
        return;
    }
    const std::optional<double>& best = view.progress.course(course).best_seconds;
    const Medal medal = course_medal(shown, course, view.progress);
    float text_x = x;
    if (best) {
        constexpr std::string_view kBest = "Best ";
        const SmallText seconds = seconds_text(*best);
        ui.text(text_x, y, kBest, kTextColor);
        text_x += ui.text_width(kBest);
        ui.text(text_x, y, seconds.view(), kSelectedColor);
        text_x += ui.text_width(seconds.view()) + kMedalGap;
        if (const std::optional<std::uint32_t> disc = medal_disc_icon(medal)) {
            ui.icon(text_x, y, line, *disc);
        }
    } else {
        ui.text(text_x, y, view.progress.course(course).finished ? "No best time yet" : "Not finished yet", kTextColor);
    }
    // The medals still to win and their times, from the right; the creator's is never announced.
    if (shown.medals) {
        const std::array goals{MedalGoal{.medal = Medal::Gold, .seconds = shown.medals->gold},
                               MedalGoal{.medal = Medal::Silver, .seconds = shown.medals->silver},
                               MedalGoal{.medal = Medal::Bronze, .seconds = shown.medals->bronze}};
        float goal_x = x + width;
        for (const MedalGoal& goal : goals) {
            const std::optional<std::uint32_t> disc = medal_disc_icon(goal.medal);
            if (goal.medal <= medal || !disc) {
                continue;
            }
            const SmallText seconds = seconds_text(goal.seconds);
            ui.text(goal_x, y, seconds.view(), kTextColor, kiln::Ui::Align::Right);
            goal_x -= ui.text_width(seconds.view()) + (kMedalGap * 0.5f) + line;
            ui.icon(goal_x, y, line, *disc);
            goal_x -= kColumnGap;
        }
    }
}

Menu::Area Menu::draw_button(kiln::Ui& ui, float x, float y, std::string_view label, const glm::vec4& color) const
{
    const float width = ui.text_width(label) + (2.0f * kButtonPad);
    const float height = ui.line_height() + (2.0f * kButtonPadY);
    const float pixels = 1.0f / ui.pixel();
    const Area area{.left = x * pixels, .top = y * pixels, .right = (x + width) * pixels, .bottom = (y + height) * pixels};
    ui.plate(x, y, width, height, kButtonStyle);
    if (pointed_at(area)) {
        ui.plate(x, y, width, height, kHoverStyle);
    }
    ui.text(x + kButtonPad, y + kButtonPadY, label, color);
    return area;
}

void Menu::draw_back(kiln::Ui& ui, float x, float y)
{
    const float size = ui.line_height(kiln::Ui::TextSize::Medium) + 8.0f;
    const float pixels = 1.0f / ui.pixel();
    back_area_ = {.left = x * pixels, .top = y * pixels, .right = (x + size) * pixels, .bottom = (y + size) * pixels};
    if (pointed_at(back_area_)) {
        ui.plate(x, y, size, size, kHoverStyle);
    }
    const float inset = size * 0.2f;
    ui.icon(x + inset, y + inset, size - (2.0f * inset), kBackIcon);
}

void Menu::draw_saved(kiln::Ui& ui, float x, float y, float width)
{
    delete_area_ = keep_area_ = {};
    const float line = ui.line_height();
    const float medium = ui.line_height(kiln::Ui::TextSize::Medium);
    if (selected() >= generated_.saved.size()) {
        ui.text(x, y, "Play a random course, then save it from the Random tab.", kTextColor);
        return;
    }
    const MenuCourse& shown = generated_.saved[selected()];
    const float height = width / kPictureAspect;
    if (generated_.picture == selected()) {
        ui.image(x, y, width, height, kiln::Ui::kExtraPicture, kPictureRadius);
    } else { // saved before it had been seen, or by an older build
        ui.plate(x, y, width, height, kCellStyle);
        constexpr std::string_view kWhen = "It gets a picture when you play it";
        const std::string_view words = ui.text_width(kWhen) <= width ? kWhen : "No picture yet"; // in a narrow window
        ui.text(x + (width * 0.5f), y + ((height - line) * 0.5f), words, kLockedColor,
                kiln::Ui::Align::Center);
    }
    y += height + kDetailGap;
    draw_name(ui, x, y, shown.name);
    if (shown.difficulty) {
        draw_rating(ui, x + width, y, *shown.difficulty);
    }
    y += medium + kRowGap;
    const float button_y = y - kButtonPadY; // their words on the line
    if (!asking_) {
        delete_area_ = draw_button(ui, x, button_y, "Delete", kTextColor);
        return;
    }
    // "Keep" where "Delete" was, so a double click deletes nothing.
    keep_area_ = draw_button(ui, x, button_y, "Keep", kSelectedColor);
    const float next = x + ((keep_area_.right - keep_area_.left) * ui.pixel()) + kMedalGap;
    delete_area_ = draw_button(ui, next, button_y, "Delete", kErrorColor);
    // Left out where it doesn't fit: the buttons and the hints below ask the same.
    constexpr std::string_view kQuestion = "Delete this course for good?";
    const float question_x = next + ((delete_area_.right - delete_area_.left) * ui.pixel()) + kDetailGap;
    if (question_x + ui.text_width(kQuestion) <= x + width) {
        ui.text(question_x, y, kQuestion, kSelectedColor);
    }
}

void Menu::draw_hints(kiln::Ui& ui, const View& view) const
{
    const InputHints& keys = view.keys;
    // What the buttons do here, along the bottom, named after the device used last.
    struct Hint {
        std::string_view key;
        std::string_view does;
    };
    std::array<Hint, 4> list{};
    std::size_t count = 0;
    const bool tabs = tab_of(screen_).has_value();
    const bool any_saved = screen_ == Screen::Saved && !generated_.saved.empty();
    if (asking_) {
        list[count++] = {.key = keys.next, .does = " delete"};
        list[count++] = {.key = keys.back, .does = " keep"};
    } else {
        const bool saving = screen_ == Screen::Random && selected() >= std::size_t{kDots};
        if (activate(view.courses.size(), view.progress).kind != Kind::None) {
            list[count++] = {.key = keys.next, .does = saving ? " save" : tabs ? " play" : " select"};
        }
        if (tabs) {
            list[count++] = {.key = keys.next_tab, .does = " next tab"};
        }
        if (any_saved) {
            list[count++] = {.key = keys.remove, .does = " delete"};
        }
        list[count++] = {.key = keys.back, .does = screen_ == Screen::Main ? " resume" : " back"};
    }
    const std::span hints = std::span{list}.first(count);
    const float line = ui.line_height();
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

void Menu::draw(kiln::Ui& ui, const View& view)
{
    forget_areas();
    if (ui.line_height() <= 0.0f) {
        return; // nothing to measure with yet
    }
    ui.panel(0.0f, 0.0f, ui.width_units(), kiln::Ui::kHeightUnits, kDimColor); // the paused game, set back
    slide_.elapsed = view.dt ? slide_.elapsed + std::min(*view.dt, kLongestStep) : Slide::kSeconds;
    if (!slide_.under_tabs) {
        slide_.apply(ui);
    }
    if (tab_of(screen_)) {
        draw_courses(ui, view);
    } else if (screen_ == Screen::Marbles) {
        draw_marbles(ui, view);
    } else if (screen_ == Screen::Controls) {
        draw_controls(ui, view);
    } else {
        draw_small(ui, view);
    }
    ui.set_opacity(1.0f);
    ui.set_offset(0.0f, 0.0f);
    if (std::exchange(fresh_, false) && pointer_) {
        (void)select_at(pointer_->x, pointer_->y, view.courses.size()); // the entry it opened under: lit from the next frame
    }
    draw_hints(ui, view);
}

} // namespace taw
