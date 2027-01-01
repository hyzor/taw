#include "hud.hpp"

#include "ghost.hpp"
#include "icons.hpp"
#include "ui_style.hpp"

#include <kiln/core/utf8.hpp>
#include <kiln/ui/ui.hpp>

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <format>
#include <numbers>
#include <system_error>
#include <utility>

namespace taw {
namespace {

using TextSize = kiln::Ui::TextSize;
using Align = kiln::Ui::Align;

// Layout in Kiln UI units (1 unit = 1/1080 of the window height, so the same proportions at every resolution).
constexpr float kMargin = 24.0f;
constexpr float kPanelFrame = 9.0f;
constexpr float kPadX = kPanelFrame + 16.0f;
constexpr float kPadY = kPanelFrame + 10.0f;
constexpr float kLineGap = 2.0f;
constexpr float kSlateOpacity = 0.88f;   // the course shows through the panel a little (user, 2026-12-25), not its frame
constexpr float kNoticeTop = 150.0f;     // a notice, centred: near the marble's part of the view, clear of it
constexpr float kSplitGap = 24.0f;       // between a split's flag and its time
constexpr float kNumberGap = 6.0f;       // between a checkpoint's flag and its number
constexpr std::size_t kMaxSplitRows = kGhostMaxCheckpoints + 1; // all of them, always in view: a level has 16 at most
// The finish card: roomier, the medal earned left of its lines.
constexpr float kCardPadX = kWindowFrame + 40.0f;
constexpr float kCardPadY = kWindowFrame + 24.0f;
constexpr float kCardRowGap = 8.0f;
constexpr float kCardHintGap = 26.0f;
constexpr float kCardHeaderGap = 14.0f;
constexpr float kHintGap = 28.0f;
constexpr float kMedalSize = 144.0f; // 288 px at 4K: about the icon's own 256
constexpr float kMedalGap = 24.0f;
constexpr float kDiscGap = 8.0f; // between the next medal's disc and its time

// The clock's unit sits closer to its number than a space would put it.
constexpr std::string_view kSecondsUnit = "s";
constexpr float kUnitGap = 4.0f;
constexpr float kTimerGap = 10.0f;    // between the stopwatch and the running clock
constexpr float kTimerShare = 0.8f;   // the stopwatch's height in the clock's line: near the flags' below it

// The menu's slate and walnut (PLAN 11.1, 18.8), in a narrower frame for the small panels; linear colours on the sRGB
// swapchain: warm off-white text and a clear green record.
constexpr kiln::UiPlateStyle kPanelStyle = plate_style({.radius = 14.0f, .frame = kPanelFrame, .shadow = 18.0f});
constexpr kiln::UiPlateStyle kRacePanelStyle = [] {
    kiln::UiPlateStyle style = kPanelStyle;
    style.fill.a = kSlateOpacity;
    return style;
}();
constexpr glm::vec4 kTitleColor{0.86f, 0.84f, 0.78f, 1.0f};
constexpr glm::vec4 kStatusColor{0.68f, 0.67f, 0.63f, 1.0f};
constexpr glm::vec4 kRecordColor{0.22f, 0.78f, 0.28f, 1.0f};
constexpr glm::vec4 kKeyColor{0.95f, 0.66f, 0.26f, 1.0f}; // keys in hints: a warm amber, apart from the text
// Splits: ahead in the record's green, behind in a clear red, even in the quiet status colour.
constexpr glm::vec4 kBehindColor{0.86f, 0.20f, 0.16f, 1.0f};


// What std::format_to_n wrote into `buffer`, without a UTF-8 character split by truncation.
std::string_view written(std::span<char> buffer, const std::format_to_n_result<char*>& result)
{
    const std::string_view text{buffer.data(), static_cast<std::size_t>(result.out - buffer.data())};
    return std::cmp_greater(result.size, buffer.size()) ? kiln::utf8::drop_split_character(text) : text;
}

// The clock's width and drawing: the number from format_hud_time(), then the unit a kUnitGap right of it.
float clock_width(const kiln::Ui& ui, std::string_view number, TextSize size) noexcept
{
    return ui.text_width(number, size) + kUnitGap + ui.text_width(kSecondsUnit, size);
}

void draw_clock(kiln::Ui& ui, float x, float y, std::string_view number, const glm::vec4& color, TextSize size)
{
    ui.text(x, y, number, color, Align::Left, size);
    ui.text(x + ui.text_width(number, size) + kUnitGap, y, kSecondsUnit, color, Align::Left, size);
}

// The split table's rows, a red flag for each checkpoint (green once taken) and a checkered one for the finish, last:
// "8.42 s" (the time to beat, quiet), then "-0.42 s" once crossed.
struct SplitRow {
    std::array<char, 4> number_buffer{};
    std::string_view number; // the checkpoint's, on a course with several
    glm::vec4 number_color = kStatusColor;
    std::array<char, 32> value_buffer{};
    std::uint32_t icon = kCheckpointFlagIcon;
    std::string_view value;
    glm::vec4 color{0.0f};
};

// Fills `row` for split `index` of `count`; false when there is nothing to show for it.
bool fill_split_row(SplitRow& row, const HudSplit& split, std::size_t index, std::size_t count, bool missed, bool skipped)
{
    const bool finish = index + 1 == count;
    row.icon = finish ? kFinishFlagIcon : split.taken ? kTakenFlagIcon : kCheckpointFlagIcon;
    row.number_color = split.taken ? kRecordColor : kStatusColor;
    if (!finish && count > 2) {
        row.number = written(row.number_buffer,
                             std::format_to_n(row.number_buffer.data(),
                                              static_cast<std::ptrdiff_t>(row.number_buffer.size()), "{}", index + 1));
    }
    if (missed) {
        row.value = "missed";
        row.color = kKeyColor;
        return true;
    }
    if (skipped) { // on a random course, where it may be
        row.value = "skipped";
        row.color = kStatusColor;
        return true;
    }
    const auto time = [&](double seconds) {
        return written(row.value_buffer, std::format_to_n(row.value_buffer.data(),
                                                          static_cast<std::ptrdiff_t>(row.value_buffer.size()),
                                                          "{:.2f} s", seconds));
    };
    if (split.run && split.best) {
        const std::optional<std::int64_t> difference = split_hundredths(*split.run, *split.best);
        if (!difference) {
            return !finish;
        }
        row.value = format_split(row.value_buffer, *difference);
        row.color = split_color(*difference);
    } else if (split.run) {
        row.value = time(*split.run);
        row.color = kTitleColor;
    } else if (split.best) {
        row.value = time(*split.best);
        row.color = kStatusColor;
    } else {
        return !finish; // the flag alone: whether it is taken
    }
    return true;
}

void draw_running(kiln::Ui& ui, std::string_view course_name, const Run& run,
                  std::span<const HudSplit> splits, const HudStars& stars)
{
    std::array<char, 32> time_buffer{};
    const std::string_view time = format_hud_time(time_buffer, run);

    std::array<SplitRow, kMaxSplitRows> rows{};
    std::size_t row_count = 0;
    // The first one not taken is the one missed.
    const std::size_t missed = run.missed_checkpoint() ? run.next_checkpoint() : splits.size();
    float value_width = 0.0f;
    float number_width = 0.0f;
    for (std::size_t i = 0; i < splits.size() && row_count < rows.size(); ++i) {
        SplitRow& row = rows[row_count];
        if (fill_split_row(row, splits[i], i, splits.size(), i == missed,
                           !splits[i].taken && run.checkpoint().value_or(0) > i)) {
            number_width = std::max(number_width, ui.text_width(row.number));
            value_width = std::max(value_width, ui.text_width(row.value));
            ++row_count;
        }
    }

    const float line = ui.line_height();
    const float time_line = ui.line_height(TextSize::Medium);
    const float timer = time_line * kTimerShare; // the stopwatch's size, and the width of the icons' column
    const float splits_width = row_count == 0 ? 0.0f
                                              : timer + (number_width > 0.0f ? kNumberGap + number_width : 0.0f) +
                                                    (value_width > 0.0f ? kSplitGap + value_width : 0.0f);
    const float clock_x = timer + kTimerGap;
    std::array<char, 16> stars_buffer{};
    std::string_view star_count; // "2/5", as large as the clock
    if (stars.total > 0) {
        star_count = written(stars_buffer, std::format_to_n(stars_buffer.data(), static_cast<std::ptrdiff_t>(stars_buffer.size()),
                                                            "{}/{}", stars.taken, stars.total));
    }
    const float width = std::max({ui.text_width(course_name), clock_x + clock_width(ui, time, TextSize::Medium),
                                  clock_x + ui.text_width(star_count, TextSize::Medium), splits_width});
    const float height = line + kLineGap + time_line + (star_count.empty() ? 0.0f : kLineGap + time_line) + (static_cast<float>(row_count) * (kLineGap + line)) +
                         (2.0f * kPadY);
    ui.plate(kMargin, kMargin, width + (2.0f * kPadX), height, kRacePanelStyle);
    const float left = kMargin + kPadX;
    float y = kMargin + kPadY;
    ui.text(left, y, course_name, kStatusColor);
    y += line + kLineGap;
    ui.icon(left, y + ((time_line - timer) * 0.5f), timer, kTimerIcon);
    draw_clock(ui, left + clock_x, y, time, kTitleColor, TextSize::Medium);
    y += time_line + kLineGap;
    if (!star_count.empty()) {
        ui.icon(left, y + ((time_line - timer) * 0.5f), timer, kStarIcon);
        ui.text(left + clock_x, y, star_count, stars.taken == stars.total ? kRecordColor : kTitleColor, Align::Left,
                TextSize::Medium);
        y += time_line + kLineGap;
    }
    for (const SplitRow& row : std::span{rows}.first(row_count)) {
        ui.icon(left + ((timer - line) * 0.5f), y, line, row.icon); // centred below the stopwatch
        ui.text(left + timer + kNumberGap, y, row.number, row.number_color);
        ui.text(left + width, y, row.value, row.color, Align::Right);
        y += line + kLineGap;
    }
}

// A checkpoint was missed: the finish won't count. In the middle, not in the panel: the player is looking at the marble.
void draw_missed(kiln::Ui& ui)
{
    constexpr std::string_view kMissed = "Checkpoint missed";
    const float width = ui.text_width(kMissed, TextSize::Medium) + (2.0f * kPadX);
    const float centre = ui.width_units() * 0.5f;
    ui.plate(centre - (width * 0.5f), kNoticeTop, width, ui.line_height(TextSize::Medium) + (2.0f * kPadY), kPanelStyle);
    ui.text(centre, kNoticeTop + kPadY, kMissed, kKeyColor, Align::Center, TextSize::Medium);
}

} // namespace

std::string_view format_record_gain(std::span<char> buffer, double seconds,
                                    std::optional<double> previous_seconds)
{
    if (previous_seconds.has_value() && seconds < *previous_seconds) {
        return written(buffer, std::format_to_n(buffer.data(), static_cast<std::ptrdiff_t>(buffer.size()),
                                                "-{:.3f} s", *previous_seconds - seconds));
    }
    return {};
}

namespace {

// The finish card: the medal earned, and right of it the time, what it did to the best, and what is left to beat.
// Little text on purpose: icons and colours say which medal and whether the time was ahead or behind.
void draw_finish(kiln::Ui& ui, const Run& run, const HudFinish& finish)
{
    const Medal medal = finish.medals.has_value() ? medal_for(run.seconds(), *finish.medals) : Medal::None;
    const std::optional<std::uint32_t> icon = medal_icon(medal);
    std::array<char, 32> time_buffer{};
    const std::string_view time = format_hud_time(time_buffer, run);

    // One headline, the best news there is. The creator's medal isn't announced before it is earned, so earning it says what
    // it is for. A first finish is always a best: that isn't news.
    std::string_view header = "Course complete!";
    glm::vec4 header_color = kKeyColor;
    if (medal == Medal::Creator) {
        header = "Creator's time beaten!";
        header_color = medal_color(medal);
    } else if (finish.new_best && finish.previous_best.has_value() && !finish.tuned) {
        header = "New record!";
        header_color = kRecordColor;
    } else if (finish.new_stars > 0) {
        header = finish.new_stars == 1 ? "New star!" : "New stars!";
    }

    // One line under the time: a tuned run's notice, what a record gained, or the split against the best.
    std::array<char, 48> result_buffer{};
    std::string_view result;
    glm::vec4 result_color = kStatusColor;
    if (finish.tuned) {
        result = "Tuned run: not saved";
    } else if (finish.new_best) {
        result = format_record_gain(result_buffer, run.seconds(), finish.previous_best);
        result_color = kRecordColor;
    } else if (finish.previous_best.has_value()) {
        if (const auto split = split_hundredths(run.seconds(), *finish.previous_best)) {
            result = format_split(result_buffer, *split);
            result_color = split_color(*split);
        }
    }

    // The last line: the next medal's disc with the time it needs.
    const std::optional<MedalGoal> goal = finish.medals.has_value() ? next_medal(medal, *finish.medals) : std::nullopt;
    const std::optional<std::uint32_t> goal_icon = goal ? medal_disc_icon(goal->medal) : std::nullopt;
    std::array<char, 32> goal_buffer{};
    const std::string_view goal_text =
        goal_icon ? written(goal_buffer,
                            std::format_to_n(goal_buffer.data(), static_cast<std::ptrdiff_t>(goal_buffer.size()),
                                             "{:.2f} s", goal->seconds))
                  : std::string_view{};

    // Under it the stars, and how many of them this run found first.
    std::array<char, 24> stars_buffer{};
    std::array<char, 16> new_buffer{};
    const bool has_stars = finish.stars.total > 0;
    const std::string_view stars_text =
        has_stars ? written(stars_buffer, std::format_to_n(stars_buffer.data(), static_cast<std::ptrdiff_t>(stars_buffer.size()), "{}/{}",
                                                           finish.stars.taken, finish.stars.total))
                  : std::string_view{};
    const std::string_view new_text =
        finish.new_stars > 0 ? written(new_buffer, std::format_to_n(new_buffer.data(), static_cast<std::ptrdiff_t>(new_buffer.size()),
                                                                    "+{}", finish.new_stars))
                             : std::string_view{};

    // The keys in their own colour. After the last course there is no next one: the menu is where to pick another.
    struct Piece {
        std::string_view text;
        glm::vec4 color;
        float gap_after = 0.0f; // the space between the two hints
    };
    const std::array<Piece, 4> hints{{
        {.text = finish.keys.restart, .color = kKeyColor},
        {.text = " restart", .color = kStatusColor, .gap_after = kHintGap},
        {.text = finish.enter_next ? finish.keys.next : finish.keys.menu, .color = kKeyColor},
        {.text = finish.enter_next ? " next" : " menu", .color = kStatusColor},
    }};

    const float large_line = ui.line_height(TextSize::Large);
    const float medium_line = ui.line_height(TextSize::Medium);
    const float line = ui.line_height();
    const float goal_width = goal_icon ? line + kDiscGap + ui.text_width(goal_text) : 0.0f;
    const float stars_width =
        has_stars ? line + kDiscGap + ui.text_width(stars_text) + (new_text.empty() ? 0.0f : kDiscGap + ui.text_width(new_text)) : 0.0f;
    const float column_width = std::max({clock_width(ui, time, TextSize::Large), ui.text_width(result, TextSize::Medium),
                                         goal_width, stars_width});
    const float column_height = large_line + (result.empty() ? 0.0f : medium_line) +
                                (goal_icon ? kCardRowGap + line : 0.0f) + (has_stars ? kCardRowGap + line : 0.0f);
    const float icon_width = icon ? (kMedalSize * kMedalIconAspect) + kMedalGap : 0.0f;
    const float body_width = icon_width + column_width;
    const float body_height = icon ? std::max(kMedalSize, column_height) : column_height;
    float hints_width = 0.0f;
    for (const Piece& piece : hints) {
        hints_width += ui.text_width(piece.text) + piece.gap_after;
    }
    const float header_width = ui.text_width(header, TextSize::Medium);
    const float width = std::max({header_width, body_width, hints_width}) + (2.0f * kCardPadX);
    const float height = medium_line + kCardHeaderGap + body_height + kCardHintGap + line + (2.0f * kCardPadY);
    const float centre = ui.width_units() * 0.5f;
    const FinishMotion motion = finish_motion(finish.seconds);
    const float top = ((kiln::Ui::kHeightUnits - height) * 0.5f) + motion.card_drop;
    if (finish.seconds < kConfettiSeconds) { // behind the card, so that it comes out from under its edge
        for (std::size_t i = 0; i < kConfettiPieces; ++i) {
            const ConfettiPiece piece = confetti_piece(i, finish.seconds, width);
            if (piece.color.a > 0.0f) {
                ui.turned_panel(centre + piece.x, top + piece.y, piece.width, piece.height, piece.angle, piece.color, piece.radius);
            }
        }
    }
    ui.set_opacity(motion.card_opacity);
    ui.plate(centre - (width * 0.5f), top, width, height, kWindowStyle);

    const float left = centre - (body_width * 0.5f);
    ui.text(centre, top + kCardPadY, header, header_color, Align::Center, TextSize::Medium);
    const float body_y = top + kCardPadY + medium_line + kCardHeaderGap;
    // Lines start at the medal's side; without a medal they are centred.
    const auto line_x = [&](float line_width) {
        return icon ? left + icon_width : centre - (line_width * 0.5f);
    };
    float y = body_y + ((body_height - column_height) * 0.5f);
    draw_clock(ui, line_x(clock_width(ui, time, TextSize::Large)), y, time, kTitleColor, TextSize::Large);
    y += large_line;
    if (!result.empty()) {
        ui.text(line_x(ui.text_width(result, TextSize::Medium)), y, result, result_color, Align::Left, TextSize::Medium);
        y += medium_line;
    }
    if (goal_icon) {
        y += kCardRowGap;
        const float x = line_x(goal_width);
        ui.icon(x, y, line, *goal_icon);
        ui.text(x + line + kDiscGap, y, goal_text, kStatusColor);
        y += line;
    }
    if (has_stars) {
        y += kCardRowGap;
        const float x = line_x(stars_width) + line + kDiscGap;
        ui.icon(x - line - kDiscGap, y, line, kStarIcon);
        ui.text(x, y, stars_text, kStatusColor);
        ui.text(x + ui.text_width(stars_text) + kDiscGap, y, new_text, kRecordColor);
    }

    float hint_x = centre - (hints_width * 0.5f);
    const float hint_y = top + height - kCardPadY - line;
    for (const Piece& piece : hints) {
        ui.text(hint_x, hint_y, piece.text, piece.color);
        hint_x += ui.text_width(piece.text) + piece.gap_after;
    }

    // Last: the medal falls in front of the rest.
    if (icon) {
        const float size = kMedalSize * motion.medal_scale;
        const float medal_x = left + (kMedalSize * kMedalIconAspect * 0.5f); // centres: the icon's square is wider
        const float medal_y = body_y + (body_height * 0.5f) - motion.medal_lift;
        ui.icon(medal_x - (size * 0.5f), medal_y - (size * 0.5f), size, *icon, motion.medal_opacity);
    }
    ui.set_opacity(1.0f);
}

} // namespace

ConfettiPiece confetti_piece(std::size_t index, double seconds, float card_width) noexcept
{
    constexpr std::array kColors{
        glm::vec4{0.90f, 0.06f, 0.05f, 1.0f}, glm::vec4{1.00f, 0.50f, 0.03f, 1.0f}, glm::vec4{0.12f, 0.62f, 0.10f, 1.0f},
        glm::vec4{0.05f, 0.30f, 0.90f, 1.0f}, glm::vec4{0.85f, 0.12f, 0.45f, 1.0f}, glm::vec4{0.35f, 0.10f, 0.75f, 1.0f},
        glm::vec4{0.95f, 0.90f, 0.80f, 1.0f},
    };
    constexpr float kPi = std::numbers::pi_v<float>;
    constexpr float kStart = 0.18f;  // s: the card is nearly in its place
    constexpr float kSpread = 0.12f; // s: they don't all leave at once
    constexpr float kDrag = 2.4f;    // 1/s: paper, fast away and soon floating
    constexpr float kFall = 620.0f;  // units/s2: so it ends up sinking at kFall / kDrag
    // Random numbers of the piece's own, 0 to 1: the fractions of its index times irrational numbers, which spread evenly.
    const auto own = [n = static_cast<double>(index + 1)](double irrational) {
        const double turns = n * irrational;
        return static_cast<float>(turns - std::floor(turns));
    };
    const float t = static_cast<float>(seconds) - kStart - (kSpread * own(0.7548776662));
    const float life = 2.4f + (1.5f * own(0.5698402910));
    if (t <= 0.0f || t >= life) {
        return {};
    }
    // By turns from the left corner, the top edge and the right corner. Angles from straight up, outwards.
    const float side = static_cast<float>(index % 3) - 1.0f;
    const float aim = side == 0.0f ? 0.9f * (own(0.6180339887) - 0.5f) : side * (0.45f + (0.65f * own(0.6180339887)));
    const float speed = 750.0f + (1150.0f * own(0.4142135624));
    const float from = side == 0.0f ? 0.8f * card_width * (own(0.7320508076) - 0.5f) : side * 0.44f * card_width;
    const float flown = (1.0f - std::exp(-kDrag * t)) / kDrag; // s, at its first speed
    const float flutter = own(0.2360679775) * 2.0f * kPi;
    const float sway = 26.0f * std::min(t, 1.0f) * std::sin((3.2f * t) + flutter);
    const float size = 9.0f + (17.0f * own(0.6457513111) * own(0.6457513111));
    // It tumbles: seen edge on, then from the back, a little darker.
    const float tumble = std::cos(((5.0f + (6.0f * own(0.3166247904))) * t) + flutter);
    const bool round = index % 5 == 0;
    const bool strip = index % 5 == 1;
    glm::vec4 color = kColors.at(static_cast<std::size_t>(own(0.8284271247) * static_cast<float>(kColors.size())) % kColors.size());
    const float shade = tumble < 0.0f ? 0.6f : 1.0f;
    const float left = std::min((life - t) / 0.6f, 1.0f);
    color = {color.r * shade, color.g * shade, color.b * shade, left};
    const float width = strip ? 0.4f * size : size;
    const float height = (strip ? 2.0f * size : round ? size : 0.7f * size) * std::max(std::abs(tumble), 0.12f);
    return {.x = from + (std::sin(aim) * speed * flown) + sway,
            .y = 20.0f - (std::cos(aim) * speed * flown) + ((kFall / kDrag) * (t - flown)),
            .width = width,
            .height = height,
            .angle = (side == 0.0f ? 1.0f : side) * (flutter + ((1.0f + (2.5f * own(0.1231056256))) * t)),
            .radius = round ? 0.5f * size : 1.5f,
            .color = color};
}

FinishMotion finish_motion(double seconds) noexcept
{
    constexpr double kCardEnd = 0.30;
    constexpr double kMedalStart = 0.20;
    constexpr double kMedalLands = 0.50;
    constexpr float kCardDrop = 48.0f;
    constexpr float kMedalLift = 70.0f;
    constexpr float kMedalGrowth = 0.6f;
    constexpr float kBounce = 7.0f;
    // How far `seconds` is from `from` to `to`, 0 to 1.
    const auto along = [seconds](double from, double to) {
        return static_cast<float>(std::clamp((seconds - from) / (to - from), 0.0, 1.0));
    };
    const float card_left = 1.0f - along(0.0, kCardEnd);
    const float fall = along(kMedalStart, kMedalLands);
    const float height = 1.0f - (fall * fall); // speeding up, as it falls
    const float bounce = along(kMedalLands, kFinishMotionSeconds);
    return {.card_opacity = 1.0f - (card_left * card_left),
            .card_drop = kCardDrop * card_left * card_left * card_left,
            .medal_opacity = std::min(fall * 2.5f, 1.0f),
            .medal_lift = (kMedalLift * height) + (kBounce * 4.0f * bounce * (1.0f - bounce)),
            .medal_scale = 1.0f + (kMedalGrowth * height)};
}

std::string_view format_hud_time(std::span<char> buffer, const Run& run)
{
    if (buffer.empty()) {
        return {};
    }
    const auto size = static_cast<std::ptrdiff_t>(buffer.size());
    if (run.state() == RunState::Finished) {
        return written(buffer, std::format_to_n(buffer.data(), size, "{:.2f}", run.seconds()));
    }
    // Tenths, rounded down, so the shown time never runs ahead of the clock (as format_run_title()).
    return written(buffer, std::format_to_n(buffer.data(), size, "{:.1f}", std::floor(run.seconds() * 10.0) / 10.0));
}

glm::vec4 medal_color(Medal medal) noexcept
{
    switch (medal) {
    case Medal::None:
        break;
    case Medal::Bronze:
        return {0.62f, 0.27f, 0.10f, 1.0f};
    case Medal::Silver:
        return {0.62f, 0.67f, 0.74f, 1.0f};
    case Medal::Gold:
        return {1.0f, 0.62f, 0.08f, 1.0f};
    case Medal::Creator:
        return {0.16f, 0.62f, 0.38f, 1.0f}; // its emerald
    }
    return kStatusColor;
}

glm::vec4 split_color(std::int64_t hundredths) noexcept
{
    if (hundredths < 0) {
        return kRecordColor;
    }
    return hundredths > 0 ? kBehindColor : kStatusColor;
}

namespace {

// `seconds` in hundredths, rounded exactly as "{:.2f}" shows it: to_chars is the conversion std::format uses, while
// llround(seconds * 100) can round a tie the other way (41 s + 6 ticks shows "41.02" but its product rounds to
// 4103). 19 characters hold at most "9999999999999999.99", so the digits never overflow and two such values subtract
// safely; a longer (or not finite) value has none: no split rather than a wrapped one.
std::optional<std::int64_t> shown_hundredths(double seconds) noexcept
{
    if (!std::isfinite(seconds)) {
        return std::nullopt; // to_chars would write "inf" or "nan"
    }
    std::array<char, 19> text{};
    const auto [end, error] =
        std::to_chars(text.data(), text.data() + text.size(), std::abs(seconds), std::chars_format::fixed, 2);
    if (error != std::errc{}) {
        return std::nullopt;
    }
    std::int64_t hundredths = 0;
    for (const char* digit = text.data(); digit != end; ++digit) {
        if (*digit != '.') {
            hundredths = (hundredths * 10) + (*digit - '0');
        }
    }
    return std::signbit(seconds) ? -hundredths : hundredths;
}

} // namespace

std::optional<std::int64_t> split_hundredths(double seconds, double reference) noexcept
{
    const std::optional<std::int64_t> shown = shown_hundredths(seconds);
    const std::optional<std::int64_t> shown_reference = shown_hundredths(reference);
    if (!shown.has_value() || !shown_reference.has_value()) {
        return std::nullopt;
    }
    return *shown - *shown_reference;
}

std::string_view format_split(std::span<char> buffer, std::int64_t hundredths)
{
    if (buffer.empty()) {
        return {};
    }
    const auto size = static_cast<std::ptrdiff_t>(buffer.size());
    if (hundredths == 0) {
        return written(buffer, std::format_to_n(buffer.data(), size, "0.00 s"));
    }
    // Unsigned magnitude: no overflow even for the most negative value.
    const std::uint64_t magnitude =
        hundredths < 0 ? 0U - static_cast<std::uint64_t>(hundredths) : static_cast<std::uint64_t>(hundredths);
    return written(buffer, std::format_to_n(buffer.data(), size, "{}{}.{:02} s", hundredths < 0 ? '-' : '+',
                                            magnitude / 100U, magnitude % 100U));
}

void draw_prompt(kiln::Ui& ui, Prompt::Lesson teaches, const LessonsDone& done, const InputHints& keys)
{
    struct Line {
        std::string_view key;
        std::string_view does;
        bool done = false;
    };
    std::array<Line, 2> list{};
    std::size_t count = 1;
    switch (teaches) {
    case Prompt::Lesson::Roll:
        list[0] = {.key = keys.roll, .does = "Roll", .done = done.rolled};
        break;
    case Prompt::Lesson::Camera:
        list = {Line{.key = keys.look, .does = "Look around", .done = done.turned},
                Line{.key = keys.recentre, .does = "Look ahead again", .done = done.recentred}};
        count = 2;
        break;
    case Prompt::Lesson::Jump:
        list[0] = {.key = keys.jump, .does = "Jump", .done = done.jumped};
        break;
    }
    const std::span lines = std::span{list}.first(count);
    constexpr float kGap = 16.0f;
    constexpr float kDot = 14.0f; // filled in green once done
    const float line = ui.line_height(TextSize::Medium);
    float key_width = 0.0f;
    float does_width = 0.0f;
    for (const Line& l : lines) {
        key_width = std::max(key_width, ui.text_width(l.key, TextSize::Medium));
        does_width = std::max(does_width, ui.text_width(l.does, TextSize::Medium));
    }
    const float width = kDot + kGap + key_width + kGap + does_width;
    const float left = (ui.width_units() - width) * 0.5f;
    const float height = (static_cast<float>(count) * (line + kLineGap)) - kLineGap;
    ui.plate(left - kPadX, kNoticeTop, width + (2.0f * kPadX), height + (2.0f * kPadY), kPanelStyle);
    float y = kNoticeTop + kPadY;
    for (const Line& l : lines) {
        constexpr glm::vec4 kOpenDot{0.16f, 0.16f, 0.15f, 1.0f};
        ui.plate(left, y + ((line - kDot) * 0.5f), kDot, kDot,
                 plate_style({.slate = l.done ? kRecordColor : kOpenDot, .radius = kDot * 0.5f, .frame = 0.0f, .shadow = 0.0f}));
        ui.text(left + kDot + kGap, y, l.key, l.done ? kRecordColor : kKeyColor, Align::Left, TextSize::Medium);
        ui.text(left + kDot + kGap + key_width + kGap, y, l.does, l.done ? kRecordColor : kTitleColor, Align::Left,
                TextSize::Medium);
        y += line + kLineGap;
    }
}

void draw_tutorial_finish(kiln::Ui& ui, const InputHints& keys)
{
    constexpr std::string_view kHeader = "Tutorial complete!";
    constexpr std::string_view kAgain = " again";
    constexpr std::string_view kNext = " first course";
    const float medium = ui.line_height(TextSize::Medium);
    const float hints = ui.text_width(keys.restart) + ui.text_width(kAgain) + kHintGap + ui.text_width(keys.next) +
                        ui.text_width(kNext);
    const float width = std::max(ui.text_width(kHeader, TextSize::Medium), hints) + (2.0f * kCardPadX);
    const float height = medium + kCardHintGap + ui.line_height() + (2.0f * kCardPadY);
    const float centre = ui.width_units() * 0.5f;
    const float top = (kiln::Ui::kHeightUnits - height) * 0.5f;
    ui.plate(centre - (width * 0.5f), top, width, height, kWindowStyle);
    ui.text(centre, top + kCardPadY, kHeader, kKeyColor, Align::Center, TextSize::Medium);
    const float y = top + kCardPadY + medium + kCardHintGap;
    float x = centre - (hints * 0.5f);
    const auto piece = [&](std::string_view text, const glm::vec4& color) {
        ui.text(x, y, text, color);
        x += ui.text_width(text);
    };
    piece(keys.restart, kKeyColor);
    piece(kAgain, kStatusColor);
    x += kHintGap;
    piece(keys.next, kKeyColor);
    piece(kNext, kStatusColor);
}

void draw_hud(kiln::Ui& ui, std::string_view course_name, const Run& run, const HudFinish& finish,
              std::span<const HudSplit> splits, const HudStars& stars)
{
    if (run.state() == RunState::Finished) {
        draw_finish(ui, run, finish);
    } else {
        draw_running(ui, course_name, run, splits, stars);
        if (run.missed_checkpoint()) {
            draw_missed(ui);
        }
    }
}

} // namespace taw
